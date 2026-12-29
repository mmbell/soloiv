/* radar_io.c — pure-C backend-neutral sweep I/O layer.
 *
 * Consumes the struct-neutral Radx accessors from radx_shim.cc and fills
 * soloiv's DGI/DDS structures with scaled int16 gate data, exactly as the
 * legacy DORADE reader does, so the render and editor code is reused
 * unchanged. Phase 1 implements the CfRadial read path; DORADE is routed
 * through the same accessors in Phase 2.
 *
 * The cached Radx volume (and the sweep/ray cursor) lives in dgi->gpptr7 as a
 * `struct rio_state` so a whole CfRadial volume stays resident across the
 * repeated dd_absorb_ray_info() calls the render/edit loops make.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>         /* access */

#include <dorade_headers.h>   /* umbrella: dd_defines.h + dd_general_info.h ... */
#include "dd_files.h"
#include "dd_time.h"
#include "radar_io.h"
#include <s2_protos.h>         /* the rest of the s2 library */

/* DORADE scan-mode codes (see translate/uf_fmt.h). */
#define RIO_DM_CAL 0
#define RIO_DM_PPI 1
#define RIO_DM_COP 2
#define RIO_DM_RHI 3
#define RIO_DM_VER 4
#define RIO_DM_TAR 5
#define RIO_DM_MAN 6
#define RIO_DM_IDL 7
#define RIO_DM_SUR 8

/* Radx::PrimaryAxis_t values (axis of antenna rotation). The vertical axes
 * (Z, Z_PRIME) describe an ordinary azimuth/elevation-surveillance scan that
 * is plotted by azimuth; the others (Y, X, Y_PRIME, X_PRIME) describe the
 * airborne tail/fuselage scanning convention plotted from rotation/tilt. */
#define RIO_AXIS_Z       0
#define RIO_AXIS_Y       1
#define RIO_AXIS_X       2
#define RIO_AXIS_Z_PRIME 3
#define RIO_AXIS_Y_PRIME 4
#define RIO_AXIS_X_PRIME 5
#define RIO_AXIS_IS_VERTICAL(a) ((a) == RIO_AXIS_Z || (a) == RIO_AXIS_Z_PRIME)

/* ------------------------------------------------------------------ *
 *  Per-DGI Radx state (stashed in dgi->gpptr7)                        *
 * ------------------------------------------------------------------ */
struct rio_state {
  RioVolH vol;
  char    path[768];
  int     swp_index;        /* which sweep within the volume          */
  int     sweep_start_ray;  /* volume ray index of this sweep's ray 0  */
  int     sweep_nrays;
  int     cursor;           /* 0..sweep_nrays-1: next ray to read      */
  int     nfields;
  RioRadar  radar;          /* captured radar/platform metadata         */
  int     radx_sweep_mode;  /* Radx::SweepMode_t of the source sweep    */
  /* Set by rio_write_ray once the cached vol holds edits that have not been
   * written to disk (rio_write_sweep_end). A HALTed edit leaves it set, and
   * the next rio_read_header then re-opens the file instead of serving the
   * half-edited vol. */
  int     dirty;
  /* Per parm[] slot: the 8-char key it was given at header read and the full
   * Radx field name behind it (long names are truncated in parm[]; the full
   * name is malloc'd, any length, NULL for an unused slot). */
  char    src_key[MAX_PARMS][12];
  char   *src_name[MAX_PARMS];
  /* The scale and bias each source slot was given at header read. The gate
   * data is quantized with these on every ray, whatever an edit has made of
   * parm[] since (rescale-field). */
  float   src_scale[MAX_PARMS], src_bias[MAX_PARMS];
  /* Fields rio_write_ray had to re-pack (an edited value did not fit their
   * native integer packing), for the notice rio_write_sweep_end posts. */
  char    repacked[256];
  int     failed;           /* a ray could not be put back: do not save     */
  int     hdr_edits;        /* RIO_HDR_* values edited in the dgi           */
  int     hdr_lost;         /* ... of those, the ones the file cannot store */
};

/* What the last rio_write_sweep_end has to tell the user (see radar_io.h). */
/* sized for the longest message: a 1 KiB path plus the field list */
static char rio_notice[1536];
static char rio_error[2048];

static struct rio_state *rio_get_state(struct dd_general_info *dgi)
{
  return (struct rio_state *) dgi->gpptr7;
}

static struct rio_state *rio_ensure_state(struct dd_general_info *dgi)
{
  struct rio_state *st = (struct rio_state *) dgi->gpptr7;
  if (!st) {
    st = (struct rio_state *) malloc(sizeof(*st));
    memset(st, 0, sizeof(*st));
    dgi->gpptr7 = (void *) st;
  }
  return st;
}

/* ------------------------------------------------------------------ *
 *  Format sniffing & filename handling                                *
 * ------------------------------------------------------------------ */

static int has_suffix(const char *s, const char *suf)
{
  size_t ls = strlen(s), lf = strlen(suf);
  return ls >= lf && strcmp(s + ls - lf, suf) == 0;
}

rio_fmt_t rio_sniff(const char *path)
{
  const char *base;
  if (!path) return RIO_FMT_UNKNOWN;
  base = strrchr(path, '/');
  base = base ? base + 1 : path;
  if (strncmp(base, "swp.", 4) == 0) return RIO_FMT_DORADE;
  if (has_suffix(base, ".nc")) return RIO_FMT_CFRADIAL;
  if (strncmp(base, "cfrad", 5) == 0) return RIO_FMT_CFRADIAL;
  return RIO_FMT_UNKNOWN;
}

int rio_filename_is_sweep(const char *name)
{
  if (!name) return 0;
  if (strstr(name, ".tmp")) return 0;
  if (strncmp(name, "swp.", 4) == 0) return 1;
  if (strncmp(name, "cfrad", 5) == 0 && has_suffix(name, ".nc")) return 1;
  return 0;
}

int rio_should_use_radx(const char *path)
{
  rio_fmt_t f = rio_sniff(path);
  if (f == RIO_FMT_CFRADIAL) return 1;     /* only Radx reads CfRadial */
#ifdef SOLOIV_DORADE_VIA_RADX
  if (f == RIO_FMT_DORADE)
    return getenv("SOLOIV_DORADE_LEGACY") ? 0 : 1;
#endif
  return 0;
}

/* Parse a CfRadial filename
 *   cfrad[2].YYYYMMDD_HHMMSS.mmm_to_..._RADAR_SCAN.nc
 * into a dd_file_name_v3 (time_stamp, radar_name, milliseconds, version). */
int rio_craack_cfradial(const char *name, struct dd_file_name_v3 *ddfn)
{
  const char *p, *dot;
  char base[256], *tok, *toks[32];
  int ntok = 0, yy, mon, dd, hh, mm, ss, ms = 0, jj, instr;
  DD_TIME dts;

  if (!name || !ddfn) return -1;
  p = strstr(name, "cfrad");
  if (!p) return -1;
  p = strchr(p, '.');             /* first dot after cfrad/cfrad2 */
  if (!p) return -1;
  p++;                            /* -> "YYYYMMDD_HHMMSS.mmm_to_..." */

  if (sscanf(p, "%4d%2d%2d_%2d%2d%2d", &yy, &mon, &dd, &hh, &mm, &ss) != 6)
    return -1;
  dot = strchr(p, '.');
  if (dot && isdigit((unsigned char) dot[1]))
    ms = atoi(dot + 1);

  memset(&dts, 0, sizeof(dts));
  dts.year = yy;
  dts.month = mon;
  dts.day = dd;
  dts.day_seconds = D_SECS(hh, mm, ss, ms);
  ddfn->time_stamp = d_time_stamp(&dts);
  ddfn->milliseconds = ms;
  ddfn->version = 1;

  /* Radar/instrument name = the token immediately after the time spec.
   * Names are cfrad[2].<t1>[_to_<t2>]_<instrument>_<scan>.nc. Token 0 is
   * "cfrad.<date>" and token 1 the time-of-day; an optional "to" + date +
   * time precede the instrument. The scan name may itself contain underscores
   * (e.g. SEAPOL_PICCOLO_LONG_SUR), so a "second-to-last token" heuristic
   * mis-reads the radar as "LONG"/"VOL1" and each file lands under its own
   * radar in the catalog -- breaking next/prev file navigation. */
  strncpy(base, name, sizeof(base) - 1);
  base[sizeof(base) - 1] = '\0';
  { char *nc = strstr(base, ".nc"); if (nc) *nc = '\0'; }
  for (tok = strtok(base, "_"); tok && ntok < 32; tok = strtok(NULL, "_"))
    toks[ntok++] = tok;
  instr = 2;                        /* no "_to_": cfrad.<date> <time> <instr> */
  for (jj = 0; jj < ntok; jj++) {
    if (strcmp(toks[jj], "to") == 0) { instr = jj + 3; break; }
  }
  if (instr < ntok)
    strncpy(ddfn->radar_name, toks[instr], sizeof(ddfn->radar_name) - 1);
  else if (ntok >= 2)
    strncpy(ddfn->radar_name, toks[ntok - 2], sizeof(ddfn->radar_name) - 1);
  else
    strcpy(ddfn->radar_name, "RADAR");
  ddfn->radar_name[sizeof(ddfn->radar_name) - 1] = '\0';
  *ddfn->comment = '\0';
  strncpy(ddfn->raw_name, name, sizeof(ddfn->raw_name) - 1);
  ddfn->raw_name[sizeof(ddfn->raw_name) - 1] = '\0';
  return 1;
}

/* ------------------------------------------------------------------ *
 *  Mapping helpers                                                    *
 * ------------------------------------------------------------------ */

/* Radx::SweepMode_t -> DORADE scan_mode. */
static int rio_dorade_scan_mode(int radx_mode)
{
  switch (radx_mode) {
    case 0:  return RIO_DM_CAL;   /* CALIBRATION */
    case 1:  return RIO_DM_PPI;   /* SECTOR */
    case 2:  return RIO_DM_COP;   /* COPLANE */
    case 3:  return RIO_DM_RHI;   /* RHI */
    case 4:  return RIO_DM_VER;   /* VERTICAL_POINTING */
    case 8:  return RIO_DM_SUR;   /* AZIMUTH_SURVEILLANCE */
    case 9:  return RIO_DM_RHI;   /* ELEVATION_SURVEILLANCE */
    case 12: return RIO_DM_TAR;   /* POINTING */
    case 15: return RIO_DM_PPI;   /* MANUAL_PPI */
    case 16: return RIO_DM_RHI;   /* MANUAL_RHI */
    default: return RIO_DM_PPI;
  }
}

/* DORADE scan_mode -> Radx::SweepMode_t (inverse of rio_dorade_scan_mode). */
static int rio_radx_scan_mode(int dorade_mode)
{
  switch (dorade_mode) {
    case RIO_DM_CAL: return 0;    /* CALIBRATION */
    case RIO_DM_PPI: return 1;    /* SECTOR */
    case RIO_DM_COP: return 2;    /* COPLANE */
    case RIO_DM_RHI: return 3;    /* RHI */
    case RIO_DM_VER: return 4;    /* VERTICAL_POINTING */
    case RIO_DM_TAR: return 12;   /* POINTING */
    case RIO_DM_MAN: return 15;   /* MANUAL_PPI */
    case RIO_DM_IDL: return 7;    /* IDLE */
    case RIO_DM_SUR: return 8;    /* AZIMUTH_SURVEILLANCE */
    default:         return -1;
  }
}

/* Radx::PlatformType_t -> DORADE radar_type (see dd_defines.h). */
static int rio_dorade_radar_type(int ptype)
{
  switch (ptype) {
    case 5: return AIR_FORE;   /* AIRCRAFT_FORE  */
    case 6: return AIR_AFT;    /* AIRCRAFT_AFT   */
    case 7: return AIR_TAIL;   /* AIRCRAFT_TAIL  */
    case 8: return AIR_LF;     /* AIRCRAFT_BELLY */
    case 4: return AIR_FORE;   /* AIRCRAFT       */
    case 3: return SHIP;       /* SHIP           */
    default: return GROUND;
  }
}

static int rio_is_airborne(int radar_type)
{
  return radar_type == AIR_FORE || radar_type == AIR_AFT ||
         radar_type == AIR_TAIL || radar_type == AIR_LF  ||
         radar_type == AIR_NOSE;
}

/* Radx marks an absent metadata value with -9999. */
#define RIO_MISSING(v) ((v) <= -9990.0)
/* soloii's "no value" sentinel for vertical velocity / vertical wind, as
 * tested by dd_ac_vel and the wind-removal code. */
#define RIO_ABSENT_SOLOII -999.0f

static float rio_or(double v, float fallback)
{
  return RIO_MISSING(v) ? fallback : (float) v;
}

/* Load the correction factors for volume ray rayIdx into dds->cfac: the
 * ray's own factors, else the volume's. An external CFAC file (the legacy
 * DEFAULT_CFAC_FILE(S) / CFAC_FILE(S) overrides, applied in rio_read_header
 * and flagged by dgi->ignore_cfacs) wins over the file's. Must run before
 * dd_radar_angles, which applies them. */
static void rio_load_cfac(struct dd_general_info *dgi, struct rio_state *st,
                          int rayIdx)
{
  struct correction_d *c = dgi->dds->cfac;
  RioCfac rc;
  if (dgi->ignore_cfacs) return;
  if (rio_vol_cfac(st->vol, rayIdx, &rc) < 0)
    memset(&rc, 0, sizeof(rc));
  c->azimuth_corr = rio_or(rc.azimuth, 0.f);
  c->elevation_corr = rio_or(rc.elevation, 0.f);
  c->range_delay_corr = rio_or(rc.range, 0.f);
  c->longitude_corr = rio_or(rc.longitude, 0.f);
  c->latitude_corr = rio_or(rc.latitude, 0.f);
  c->pressure_alt_corr = rio_or(rc.pressure_alt, 0.f);
  c->radar_alt_corr = rio_or(rc.altitude, 0.f);
  c->ew_gndspd_corr = rio_or(rc.ew_vel, 0.f);
  c->ns_gndspd_corr = rio_or(rc.ns_vel, 0.f);
  c->vert_vel_corr = rio_or(rc.vert_vel, 0.f);
  c->heading_corr = rio_or(rc.heading, 0.f);
  c->roll_corr = rio_or(rc.roll, 0.f);
  c->pitch_corr = rio_or(rc.pitch, 0.f);
  c->drift_corr = rio_or(rc.drift, 0.f);
  c->rot_angle_corr = rio_or(rc.rotation, 0.f);
  c->tilt_corr = rio_or(rc.tilt, 0.f);
}

/* Fill the georeference block (dds->asib) from a Radx ray. Radx's -9999
 * "missing" never reaches the asib: vertical velocity / vertical wind become
 * soloii's -999 "absent" sentinel, horizontal winds and change rates become
 * 0, and a missing altitude AGL falls back to the MSL altitude (as soloii's
 * generic reader does), noted in dgi->rio_agl_missing. */
static void rio_fill_asib(struct dd_general_info *dgi, const RioRay *ray)
{
  struct platform_i *a = dgi->dds->asib;
  a->latitude = (float) ray->georef_lat;
  a->longitude = (float) ray->georef_lon;
  a->altitude_msl = (float) ray->georef_alt_km;
  if (RIO_MISSING(ray->altitude_agl_km)) {
    a->altitude_agl = a->altitude_msl;
    dgi->rio_agl_missing = YES;
  } else {
    a->altitude_agl = (float) ray->altitude_agl_km;
  }
  a->heading = (float) ray->heading;
  a->roll = (float) ray->roll;
  a->pitch = (float) ray->pitch;
  a->drift_angle = (float) ray->drift;
  a->rotation_angle = (float) ray->rotation;
  a->tilt = (float) ray->tilt;
  a->ew_velocity = rio_or(ray->ew_velocity, 0.f);
  a->ns_velocity = rio_or(ray->ns_velocity, 0.f);
  a->vert_velocity = rio_or(ray->vert_velocity, RIO_ABSENT_SOLOII);
  a->ew_horiz_wind = rio_or(ray->ew_wind, 0.f);
  a->ns_horiz_wind = rio_or(ray->ns_wind, 0.f);
  a->vert_wind = rio_or(ray->vert_wind, RIO_ABSENT_SOLOII);
  a->heading_change = rio_or(ray->heading_rate, 0.f);
  a->pitch_change = rio_or(ray->pitch_rate, 0.f);
}

/* Populate dds->ryib + dds->asib (+ cfac) from Radx volume ray rayIdx and
 * compute the derived radar_angles (ra) using the same Testud georef the
 * legacy DORADE reader uses, so beam positioning is identical for ground and
 * airborne data. */
static void rio_fill_ray_angles(struct dd_general_info *dgi,
                                struct rio_state *st, int rayIdx,
                                const RioRay *ray)
{
  DDS_PTR dds = dgi->dds;
  dds->ryib->azimuth = (float) ray->az_deg;
  dds->ryib->elevation = (float) ray->el_deg;
  if (ray->has_georef)
    rio_fill_asib(dgi, ray);
  rio_load_cfac(dgi, st, rayIdx);
  dd_radar_angles(dds->asib, dds->cfac, dds->ra, dgi);
}

/* §4.2.1 field scale/bias selection. Packed integer fields carry the file's
 * own packing straight through (lossless). Float-on-disk fields fall back to
 * a default step of 0.01 for now (data-driven scaling is the Phase-7
 * refinement; the arthur2015 samples are all packed and never hit it). */
static void rio_pick_scale(const RioField *fld, float *scale, float *bias)
{
  switch (fld->data_type) {
    case RIO_SI08:
    case RIO_SI16:
    case RIO_SI32:
    case RIO_UI08:
    case RIO_UI16:
    case RIO_UI32:
      if (fld->scale != 0.0) {
        *scale = (float) (1.0 / fld->scale);
        *bias  = (float) (-fld->offset / fld->scale);
        return;
      }
      /* fall through if scale is degenerate */
    default:
      *scale = 100.0f;   /* TODO(phase7): data-driven scale for FL32 fields */
      *bias  = 0.0f;
      break;
  }
}

/* ------------------------------------------------------------------ *
 *  Build dgi->source_rat from Radx ray angles                         *
 *  (mirrors dd_create_dynamic_rotang_info's memory layout)            *
 * ------------------------------------------------------------------ */
static int rio_build_rotang(struct dd_general_info *dgi, struct rio_state *st,
                            int dorade_scan_mode)
{
  const int angle_ndx_size = 480;
  int size, mm, ii, a_offset;
  int nrays = st->sweep_nrays;
  struct rot_ang_table *rat;
  struct rot_table_entry *entry;
  int32_t *ang_index;

  if (nrays <= 0) return -1;

  if (dgi->source_rat) {
    free(dgi->source_rat);
    dgi->source_rat = NULL;
  }

  size = sizeof(struct rot_ang_table);
  size = ((size - 1) / 8 + 1) * 8;          /* 8-byte align tables */
  mm = size;
  size += angle_ndx_size * sizeof(int32_t)
        + nrays * sizeof(struct rot_table_entry);

  rat = (struct rot_ang_table *) malloc(size);
  if (!rat) return -1;
  memset(rat, 0, size);
  dgi->source_rat = rat;

  memcpy(rat->name_struct, "RKTB", 4);
  rat->sizeof_struct = size;
  rat->angle2ndx = (float) angle_ndx_size / 360.0f;
  rat->ndx_que_size = angle_ndx_size;
  rat->first_key_offset = mm + angle_ndx_size * sizeof(int32_t);
  rat->angle_table_offset = mm;
  rat->num_rays = nrays;

  entry = (struct rot_table_entry *) ((char *) rat + rat->first_key_offset);
  for (ii = 0; ii < nrays; ii++, entry++) {
    RioRay r;
    if (rio_vol_ray(st->vol, st->sweep_start_ray + ii, &r) != 0)
      return -1;
    rio_fill_ray_angles(dgi, st, st->sweep_start_ray + ii, &r);
    entry->rotation_angle = (float) dd_rotation_angle(dgi);
    entry->offset = ii;
    entry->size = 0;
  }
  (void) dorade_scan_mode;

  a_offset = rat->angle_table_offset;
  ang_index = (int32_t *) ((char *) rat + a_offset);
  for (ii = 0; ii < angle_ndx_size; ii++)
    ang_index[ii] = -1;
  entry = (struct rot_table_entry *) ((char *) rat + rat->first_key_offset);
  for (ii = 0; ii < nrays; ii++, entry++) {
    int jj = (int) (entry->rotation_angle * rat->angle2ndx);
    if (jj < 0 || jj > angle_ndx_size - 1) jj = 0;
    ang_index[jj] = ii;
  }
  return 0;
}

/* ------------------------------------------------------------------ *
 *  Header read                                                        *
 * ------------------------------------------------------------------ */
int rio_read_header(struct dd_general_info *dgi)
{
  struct rio_state *st;
  DDS_PTR dds = dgi->dds;
  RioSweep sw;
  RioRadar radar;
  RioRay ray0;
  char path[768];
  int scan_mode, radar_type, pn, i;

  st = rio_ensure_state(dgi);

  /* Build the full path from directory + filename. */
  snprintf(path, sizeof(path), "%s%s", dgi->directory_name,
           dgi->sweep_file_name);

  /* Open (or reuse) the cached volume. A vol holding unwritten edits (a
   * HALTed edit pass) is never reused: re-read the file from disk. */
  if (st->vol && (strcmp(st->path, path) != 0 || st->dirty)) {
    rio_vol_close(st->vol);
    st->vol = NULL;
  }
  st->dirty = st->failed = 0;
  st->repacked[0] = '\0';
  st->hdr_edits = st->hdr_lost = 0;
  if (!st->vol) {
    st->vol = rio_vol_open(path);
    if (!st->vol) {
      fprintf(stderr, "rio_read_header: Radx failed to open %s\n", path);
      return -1;
    }
    strncpy(st->path, path, sizeof(st->path) - 1);
    st->path[sizeof(st->path) - 1] = '\0';
  }

  /* Which sweep within the volume? Sweep navigation sets dgi->rio_req_sweep
   * (0 for single-sweep files and DORADE). Clamp to the volume's range so a
   * stale request can never read out of bounds. This is evaluated on every
   * header read -- including cached re-reads of the same file -- so stepping
   * to another sweep of an already-open volume needs no reopen. */
  {
    int nsw = rio_vol_nsweeps(st->vol);
    int want = dgi->rio_req_sweep;
    if (nsw < 1) nsw = 1;
    if (want < 0) want = 0;
    if (want >= nsw) want = nsw - 1;
    st->swp_index = want;
  }

  if (rio_vol_sweep(st->vol, st->swp_index, &sw) != 0) return -1;
  if (rio_vol_radar(st->vol, &radar) != 0) return -1;
  st->sweep_start_ray = sw.start_ray;
  st->sweep_nrays = sw.nrays;
  st->cursor = 0;
  st->radar = radar;
  st->radx_sweep_mode = sw.sweep_mode;

  if (rio_vol_ray(st->vol, sw.start_ray, &ray0) != 0) return -1;
  radar_type = rio_dorade_radar_type(radar.platform_type);
  /* The axis of rotation -- not the platform label -- decides how the beam
   * is positioned. Tail/fuselage scans (Y/X/Y_PRIME/X_PRIME) use the DORADE
   * AIR scan mode so dd_rotation_angle / dd_azimuth_angle take the
   * platform-georeferenced (rotation/tilt) branch. A vertical axis (Z/Z_PRIME)
   * is an ordinary azimuth/elevation surveillance PPI plotted from the
   * earth-relative azimuth -- even when the platform is a moving ship that the
   * source mislabels platform_type=aircraft (e.g. SEAPOL). In that case drop
   * the airborne radar_type too, so the georef-projection display paths are
   * bypassed and the sweep renders as a plain ground-style PPI (as HawkEye
   * does). */
  if (rio_is_airborne(radar_type) &&
      !RIO_AXIS_IS_VERTICAL(radar.primary_axis)) {
    scan_mode = AIR;
  } else {
    scan_mode = rio_dorade_scan_mode(sw.sweep_mode);
    if (rio_is_airborne(radar_type)) {
      radar_type = GROUND;
    }
  }

  /* ---- radar descriptor ---- */
  str_terminate(dgi->radar_name, radar.instrument, 8);
  str_terminate(dds->radd->radar_name, radar.instrument, 8);
  dds->radd->scan_mode = scan_mode;
  dds->radd->radar_type = radar_type;
  dds->radd->radar_latitude = (float) radar.lat_deg;
  dds->radd->radar_longitude = (float) radar.lon_deg;
  dds->radd->radar_altitude = (float) radar.alt_km;
  /* this sweep's own values: the sweeps of a volume can differ */
  dds->radd->eff_unamb_vel = (float) ray0.nyquist_mps;
  dds->radd->eff_unamb_range = (float) ray0.unambig_range_km;
  dds->radd->interpulse_per1 = (float) ray0.ipp1_ms;
  dds->radd->interpulse_per2 = (float) ray0.ipp2_ms;
  dds->radd->horz_beam_width = rio_or(radar.beam_width_h_deg, 0.f);
  dds->radd->vert_beam_width = rio_or(radar.beam_width_v_deg, 0.f);
  dds->radd->data_compress = 0;

  /* ---- correction factors ---- */
  /* As the legacy reader does on CFAC: an external default CFAC file
   * (DEFAULT_CFAC_FILE[S]), or CFAC_FILE[S] / ELD_CFAC_FILES, wins over the
   * file's own factors; otherwise the file's are loaded per ray. */
  memset(dds->cfac, 0, sizeof(*dds->cfac));
  strncpy(dds->cfac->correction_des, "CFAC", 4);
  dds->cfac->correction_des_length = sizeof(*dds->cfac);
  dgi->ignore_cfacs = NO;
  {
    char *cf = getenv("DEFAULT_CFAC_FILES");
    struct cfac_wrap *cfw;
    if (!cf) cf = getenv("DEFAULT_CFAC_FILE");
    if (cf) {
      printf("Absorbing CFAC file\n");
      if (dd_absorb_cfac(cf, dgi->radar_name, dds->cfac))
        dgi->ignore_cfacs = YES;
    } else if ((cfw = ddswp_nab_cfacs(dgi->radar_name))) {
      for (; cfw; cfw = cfw->next) {
        if (strstr("default", cfw->frib_file_name)) {
          memcpy(dds->cfac, cfw->cfac, sizeof(*cfw->cfac));
          dgi->ignore_cfacs = YES;
          break;
        }
      }
    }
  }
  rio_load_cfac(dgi, st, sw.start_ray);

  /* ---- platform (georef / ground location) ---- */
  dgi->rio_agl_missing = NO;
  if (ray0.has_georef) {
    rio_fill_asib(dgi, &ray0);
  } else {
    dds->asib->latitude = (float) radar.lat_deg;
    dds->asib->longitude = (float) radar.lon_deg;
    dds->asib->altitude_msl = (float) radar.alt_km;
    dds->asib->altitude_agl =
      (float) (radar.agl_km > 0 ? radar.agl_km : radar.alt_km);
  }

  /* ---- cell vector (range geometry) ---- */
  /* The rays of a CfRadial-1 sweep can differ in length ("ragged", stored
   * with n_points): make room for the longest, not just for the first ray's
   * gates. rio_read_ray marks the gates past a ray's own end bad. */
  for (i = 1; i < sw.nrays; i++) {
    int ng = rio_vol_ray_ngates(st->vol, sw.start_ray + i);
    if (ng > ray0.n_gates) ray0.n_gates = ng;
  }
  /* Clamp to what dist_cells[] can actually hold. The fill loops below were
   * already bounded by MAXCVGATES, but number_cells was not, so a sweep with
   * more gates than that left the count describing more cells than the array
   * held and every downstream "for (i = 0; i < number_cells; ...)" over
   * dist_cells ran off the end. */
  if (ray0.n_gates > MAXCVGATES) {
    fprintf(stderr, "rio_read_header: %d gates exceeds MAXCVGATES (%d);"
                    " clipping range\n", ray0.n_gates, MAXCVGATES);
    ray0.n_gates = MAXCVGATES;
  }
  dds->celv->number_cells = ray0.n_gates;
  for (i = 0; i < ray0.n_gates && i < MAXCVGATES; i++) {
    dds->celv->dist_cells[i] =
      (float) ((ray0.start_range_km + i * ray0.gate_spacing_km) * 1000.0);
  }
  memcpy(dds->celvc, dds->celv,
         sizeof(struct cell_d));   /* header only; dist_cells aliased below */
  for (i = 0; i < ray0.n_gates && i < MAXCVGATES; i++)   /* corrected ranges */
    dds->celvc->dist_cells[i] =
      dds->celv->dist_cells[i] + dds->cfac->range_delay_corr;

  /* Build the range->cell lookup table that dd_cell_num/dd_range_gate (the
   * click readout + clipping) depend on. Without this, a data-cell click
   * dereferences a NULL LUT and segfaults. */
  dd_set_uniform_cells(dds);

  /* ---- sweep info ---- */
  dds->swib->num_rays = sw.nrays;
  dds->swib->fixed_angle = (float) sw.fixed_angle;
  dds->swib->sweep_num = sw.sweep_num;
  str_terminate(dds->swib->radar_name, radar.instrument, 8);
  {
    RioRay rlast;
    rio_fill_ray_angles(dgi, st, sw.start_ray, &ray0);
    dds->swib->start_angle = (float) dd_rotation_angle(dgi);
    if (rio_vol_ray(st->vol, sw.start_ray + sw.nrays - 1, &rlast) == 0) {
      rio_fill_ray_angles(dgi, st, sw.start_ray + sw.nrays - 1, &rlast);
      dds->swib->stop_angle = (float) dd_rotation_angle(dgi);
    }
  }

  /* ---- volume header (mostly for time/writer) ---- */
  {
    time_t ts = (time_t) radar.start_time_secs;
    struct tm tmv;
    gmtime_r(&ts, &tmv);
    dds->vold->year = tmv.tm_year + 1900;
    dds->vold->month = tmv.tm_mon + 1;
    dds->vold->day = tmv.tm_mday;
    dds->vold->volume_num = 1;
  }

  /* ---- parameters / fields ---- */
  st->nfields = rio_vol_nfields(st->vol);
  if (st->nfields > MAX_PARMS) st->nfields = MAX_PARMS;
  /* Clear the whole presence map first. Only indices below nfields are set
   * below, so without this a field from a previously loaded, wider sweep
   * stayed marked present with stale parm[]/qdat_ptrs[] -- and an editor
   * "ignore-field" (which clears field_present) leaked into every later
   * sweep. The legacy DORADE reader has always done this on RADD
   * (swp_file_acc.c); the Radx path was missing it. */
  for (i = 0; i < MAX_PARMS; i++)
    dds->field_present[i] = NO;
  for (pn = 0; pn < MAX_PARMS; pn++) {
    free(st->src_name[pn]);
    st->src_name[pn] = NULL;
    st->src_key[pn][0] = '\0';
  }
  for (pn = 0; pn < st->nfields; pn++) {
    RioField fm;
    float scale = 100.0f, bias = 0.0f;
    struct parameter_d *parm = dds->parm[pn];
    const char *full;
    if (rio_vol_field(st->vol, pn, &fm) != 0) continue;
    rio_pick_scale(&fm, &scale, &bias);

    str_terminate(parm->parameter_name, fm.name, 8);
    /* Remember which source field this slot holds, by full name, so the
     * writer can put edits back under it (and tell a slot the editor has
     * re-used for a new field from the source field it replaced). */
    full = rio_vol_field_name(st->vol, pn);
    snprintf(st->src_key[pn], sizeof(st->src_key[pn]), "%s",
             parm->parameter_name);
    st->src_name[pn] = strdup(full ? full : fm.name);
    str_terminate(parm->param_units, fm.units, 8);
    parm->binary_format = DD_16_BITS;
    parm->parameter_scale = scale;
    parm->parameter_bias = bias;
    st->src_scale[pn] = scale;
    st->src_bias[pn] = bias;
    parm->bad_data = DELETE_FLAG;            /* -32768 */
    parm->offset_to_data = 0;
    parm->number_cells = ray0.n_gates;
    parm->meters_to_first_cell = (float) (ray0.start_range_km * 1000.0);
    parm->meters_between_cells = (float) (ray0.gate_spacing_km * 1000.0);
    parm->eff_unamb_vel = (float) ray0.nyquist_mps;

    dds->field_present[pn] = YES;
    dds->number_cells[pn] = ray0.n_gates;
    dds->field_id_num[pn] = dd_return_id_num(parm->parameter_name);
    dds->parm[pn]->binary_format = DD_16_BITS;
    dd_alloc_data_field(dgi, pn);            /* mallocs qdat_ptrs[pn] */
  }
  dgi->num_parms = st->nfields;
  dgi->source_num_parms = st->nfields;
  dds->radd->num_parameter_des = st->nfields;

  /* ---- bookkeeping & rotation table ---- */
  dgi->source_num_rays = sw.nrays;
  dgi->source_ray_num = 0;
  dgi->new_sweep = YES;
  dgi->new_vol = YES;
  dgi->source_fmt = CFRADIAL_FMT;

  if (rio_build_rotang(dgi, st, scan_mode) != 0) {
    fprintf(stderr, "rio_read_header: failed to build rotation table\n");
    return -1;
  }
  return sw.nrays;
}

/* ------------------------------------------------------------------ *
 *  Ray read                                                           *
 * ------------------------------------------------------------------ */
int rio_read_ray(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  DDS_PTR dds = dgi->dds;
  RioRay ray;
  int rayIdx, pn, i, ncells;
  time_t ts;
  struct tm tmv;

  if (!st || !st->vol) return 0;
  if (st->cursor >= st->sweep_nrays) return 0;     /* end of sweep */

  rayIdx = st->sweep_start_ray + st->cursor;
  if (rio_vol_ray(st->vol, rayIdx, &ray) != 0) return 0;

  /* ---- ray info (az/el, platform georef, derived radar angles) ---- */
  rio_fill_ray_angles(dgi, st, rayIdx, &ray);
  dds->ryib->sweep_num = dds->swib->sweep_num;
  dds->ryib->ray_status = 0;

  ts = (time_t) ray.time_secs;
  gmtime_r(&ts, &tmv);
  dds->ryib->julian_day = tmv.tm_yday + 1;
  dds->ryib->hour = tmv.tm_hour;
  dds->ryib->minute = tmv.tm_min;
  dds->ryib->second = tmv.tm_sec;
  dds->ryib->millisecond = (short) (ray.nano_secs * 1e-6);

  dgi->time = (double) ray.time_secs + ray.nano_secs * 1e-9;
  if (st->cursor == 0) dgi->time0 = dgi->time;

  /* ---- gate data: re-quantize Radx fl32 to scaled int16 ---- */
  ncells = dds->celv->number_cells;
  for (pn = 0; pn < st->nfields; pn++) {
    struct parameter_d *parm = dds->parm[pn];
    short *qq = (short *) dds->qdat_ptrs[pn];
    const float *data = NULL;
    int ng = 0;
    float missing = 0.0f;
    double scale, bias;

    if (!qq) continue;
    /* An edit may have rescaled the field on the previous ray: every ray
     * starts out as the header read left it. */
    parm->parameter_scale = st->src_scale[pn];
    parm->parameter_bias = st->src_bias[pn];
    scale = parm->parameter_scale;
    bias = parm->parameter_bias;

    if (rio_vol_ray_field_fl32(st->vol, rayIdx, pn, &data, &ng, &missing)
        != 0) {
      for (i = 0; i < ncells; i++) qq[i] = (short) DELETE_FLAG;
      continue;
    }
    for (i = 0; i < ncells; i++) {
      float v;
      double s;
      if (i >= ng) { qq[i] = (short) DELETE_FLAG; continue; }
      v = data[i];
      if (v == missing || !isfinite(v)) { qq[i] = (short) DELETE_FLAG; continue; }
      s = floor(v * scale + bias + 0.5);
      if (s >  32767.0) s =  32767.0;
      if (s < -32767.0) s = -32767.0;      /* reserve -32768 for bad */
      qq[i] = (short) s;
    }
  }

  dgi->source_ray_num = st->cursor + 1;    /* 1-based for dd_ray_coverage */
  st->cursor++;
  return 1;
}

/* ------------------------------------------------------------------ */
void rio_rewind(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  if (st) st->cursor = 0;
}

void rio_seek_ray(struct dd_general_info *dgi, int ray_index)
{
  struct rio_state *st = rio_get_state(dgi);
  if (!st) return;
  if (ray_index < 0) ray_index = 0;
  if (ray_index > st->sweep_nrays) ray_index = st->sweep_nrays;
  st->cursor = ray_index;
}

void rio_close(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  int i;
  if (!st) return;
  if (st->vol) rio_vol_close(st->vol);
  for (i = 0; i < MAX_PARMS; i++) free(st->src_name[i]);
  free(st);
  dgi->gpptr7 = NULL;
}

/* Drop the cached input volume so the next rio_read_header re-opens the file
 * from disk. The read cache (gpptr7) is keyed on path and only refreshed when
 * the path changes; an in-place edit overwrites the sweep under the same name,
 * so without this a repaint / replot / subsequent edit keeps reading the stale
 * pre-edit volume. The per-DGI state struct is kept; only the open handle and
 * the cached path are cleared. */
void rio_invalidate_read(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  if (!st) return;
  if (st->vol) rio_vol_close(st->vol);
  st->vol = NULL;
  st->path[0] = '\0';
  st->dirty = 0;
}

/* Number of sweeps in the currently-loaded volume (0 if none open). Used by
 * sweep navigation to decide whether to step within the volume or advance to
 * the next file. The volume is read in full on load, so this is the real
 * count -- including for multi-sweep CfRadial volumes. */
int rio_volume_nsweeps(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  if (!st || !st->vol) return 0;
  return rio_vol_nsweeps(st->vol);
}

/* The sweep index within the volume that the last read returned. */
int rio_current_sweep(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  if (!st || !st->vol) return 0;
  return st->swp_index;
}

/* ================================================================== *
 *  Write path                                                         *
 * ================================================================== */

int rio_is_managed(struct dd_general_info *dgi)
{
  return dgi->source_fmt == CFRADIAL_FMT;
}

void rio_mark_header_edit(struct dd_general_info *dgi, int what)
{
  struct rio_state *st;
  if (!rio_is_managed(dgi) || !(st = rio_get_state(dgi))) return;
  st->hdr_edits |= what;
}

/* Put the edited header values on volume ray rayIdx. */
static int rio_write_header_edits(struct dd_general_info *dgi,
                                  struct rio_state *st, int rayIdx)
{
  DDS_PTR dds = dgi->dds;
  struct cell_d *celv = dds->celv;
  int what = st->hdr_edits, nc = celv->number_cells, lost;
  RioHeader h;

  memset(&h, 0, sizeof(h));
  h.nyquist_mps = dds->radd->eff_unamb_vel;
  h.fixed_angle = dds->swib->fixed_angle;
  h.start_range_km = celv->dist_cells[0] / 1000.0;
  /* over the whole ray: the difference of two float ranges is coarse */
  h.gate_spacing_km = nc > 1
    ? ((double) celv->dist_cells[nc-1] - celv->dist_cells[0])
      / (nc - 1) / 1000.0
    : 0.0;
  if (nc < 2 && (what & RIO_HDR_SPACING)) {
    st->hdr_lost |= RIO_HDR_SPACING;
    what &= ~RIO_HDR_SPACING;
  }
  h.lat_deg = dds->asib->latitude;
  h.lon_deg = dds->asib->longitude;
  h.alt_km = dds->asib->altitude_msl;
  h.agl_km = dds->asib->altitude_agl;
  h.ipp1_ms = dds->radd->interpulse_per1;
  h.ipp2_ms = dds->radd->interpulse_per2;
  h.tilt = dds->asib->tilt;
  h.rotation = dds->asib->rotation_angle;
  h.el_deg = dds->ryib->elevation;
  h.az_deg = dds->ryib->azimuth;
  if (what & RIO_HDR_SCAN_MODE) {
    /* A platform scanning about its own axis is AIR whatever the sweep mode
     * says, and nothing else is (see rio_read_header). */
    int air = rio_is_airborne(rio_dorade_radar_type(st->radar.platform_type))
      && !RIO_AXIS_IS_VERTICAL(st->radar.primary_axis);
    h.sweep_mode = rio_radx_scan_mode(dds->radd->scan_mode);
    if (air || h.sweep_mode < 0) {
      if (!(air && dds->radd->scan_mode == AIR))
        st->hdr_lost |= RIO_HDR_SCAN_MODE;
      what &= ~RIO_HDR_SCAN_MODE;
    }
  }
  lost = rio_vol_put_header(st->vol, rayIdx, st->swp_index, what, &h);
  if (lost < 0) return -1;
  st->hdr_lost |= lost;
  return 0;
}

/* Add to rio_notice the header values the file has no place for, and the
 * ones it keeps once for all of its sweeps. */
static void rio_header_notice(struct rio_state *st, const char *base,
                              int nsweeps, int has_georef)
{
  static const struct { int bit; const char *name; } names[] = {
    { RIO_HDR_SPACING, "cell-spacing" }, { RIO_HDR_AGL, "agl-altitude" },
    { RIO_HDR_SCAN_MODE, "scan-mode" }, { RIO_HDR_IPP2, "ipp2" },
    { RIO_HDR_TILT, "tilt-angle" }, { RIO_HDR_ROTATION, "rotation-angle" },
  };
  char list[128] = "";
  size_t i, l;

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    if (!(st->hdr_lost & names[i].bit)) continue;
    l = strlen(list);
    snprintf(list + l, sizeof(list) - l, "%s%s", l ? ", " : "",
             names[i].name);
  }
  l = strlen(rio_notice);
  if (list[0]) {
    snprintf(rio_notice + l, sizeof(rio_notice) - l,
             "%s%s: header-value NOT saved for %s: this file has no place"
             " for the new value", l ? "\n" : "", base, list);
    l = strlen(rio_notice);
  }
  if (nsweeps > 1 && !has_georef &&
      (st->hdr_edits & (RIO_HDR_LAT | RIO_HDR_LON | RIO_HDR_ALT |
                        RIO_HDR_AGL)))
    snprintf(rio_notice + l, sizeof(rio_notice) - l,
             "%s%s: the radar location is stored once for the volume; the new"
             " value applies to all %d sweeps", l ? "\n" : "", base, nsweeps);
}

/* Write the edited ray back into the source vol (see radar_io.h). */
int rio_write_ray(struct dd_general_info *dgi)
{
  DDS_PTR dds = dgi->dds;
  struct rio_state *st = rio_get_state(dgi);
  unsigned char wrote[MAX_PARMS];
  int pn, rayIdx, ok = 1, ncells = dds->celv->number_cells;

  if (!st || !st->vol || st->cursor < 1) {
    fprintf(stderr, "rio_write_ray: no ray has been read on this dgi\n");
    return 0;
  }
  /* rio_read_ray has advanced the cursor past the ray being written. */
  rayIdx = st->sweep_start_ray + st->cursor - 1;
  memset(wrote, 0, sizeof(wrote));

  if (st->hdr_edits && rio_write_header_edits(dgi, st, rayIdx) < 0)
    ok = 0;

  /* every slot: num_parms counts the present fields, so with one ignored it
   * can stop short of the last */
  for (pn = 0; pn < MAX_PARMS; pn++) {
    struct parameter_d *parm = dds->parm[pn];
    char key[12], units[12];
    const char *name;
    int existing, rc;
    if (!dds->field_present[pn] || !dds->qdat_ptrs[pn]) continue;
    str_terminate(key, parm->parameter_name, 8);
    str_terminate(units, parm->param_units, 8);
    existing = pn < st->nfields && st->src_name[pn] &&
               strcmp(key, st->src_key[pn]) == 0;
    name = existing ? st->src_name[pn] : key;
    rc = rio_vol_put_ray_field_si16(st->vol, rayIdx, name, units, ncells,
                                    parm->parameter_scale,
                                    parm->parameter_bias,
                                    (short) parm->bad_data,
                                    (const short *) dds->qdat_ptrs[pn], 1);
    if (rc < 0)
      ok = 0;
    else if (rc == 2) {             /* re-packed as float: say so once */
      size_t l = strlen(st->repacked);
      snprintf(st->repacked + l, sizeof(st->repacked) - l, "%s%s",
               l ? ", " : "", name);
    }
    if (existing) wrote[pn] = 1;
  }
  /* A source field the editor did not write for this ray was dropped
   * (ignore-field) or its slot re-used: drop it from the ray too. */
  for (pn = 0; pn < st->nfields; pn++) {
    if (!wrote[pn] && st->src_name[pn] &&
        rio_vol_remove_ray_field(st->vol, rayIdx, st->src_name[pn]) < 0)
      ok = 0;
  }
  rio_vol_mark_written(st->vol, rayIdx);
  st->dirty = 1;
  if (!ok) st->failed = 1;
  return ok;
}

int rio_write_sweep_end(struct dd_general_info *dgi)
{
  struct rio_state *st = rio_get_state(dgi);
  char path[1024];
  const char *base;
  size_t dl;
  int rc, nsweeps, has_georef = 0;
  RioRay ray;

  rio_notice[0] = '\0';
  rio_error[0] = '\0';
  if (!st || !st->vol || !st->dirty) return 1;      /* nothing to write */
  /* Same name as the source, in the (possibly redirected) output dir. */
  base = strrchr(st->path, '/');
  base = base ? base + 1 : st->path;
  dl = strlen(dgi->directory_name);
  if (dl)
    snprintf(path, sizeof(path), "%s%s%s", dgi->directory_name,
             dgi->directory_name[dl - 1] == '/' ? "" : "/", base);
  else
    snprintf(path, sizeof(path), "%s", st->path);

  /* Corrections from an external file go into the metadata, as the DORADE
   * writer has always done. The angles stay the file's own, so the next read
   * applies them once and new ones can replace them. */
  if (dgi->ignore_cfacs && !st->failed) {
    const struct correction_d *c = dgi->dds->cfac;
    RioCfac rc = {
      c->azimuth_corr, c->elevation_corr, c->range_delay_corr,
      c->longitude_corr, c->latitude_corr, c->pressure_alt_corr,
      c->radar_alt_corr, c->ew_gndspd_corr, c->ns_gndspd_corr,
      c->vert_vel_corr, c->heading_corr, c->roll_corr, c->pitch_corr,
      c->drift_corr, c->rot_angle_corr, c->tilt_corr
    };
    if (rio_vol_put_cfac(st->vol, &rc) < 0) st->failed = 1;
  }

  /* asked now: writing uses up the vol */
  nsweeps = rio_vol_nsweeps(st->vol);
  if (rio_vol_ray(st->vol, st->sweep_start_ray, &ray) == 0)
    has_georef = ray.has_georef;

  if (st->failed) {
    snprintf(rio_error, sizeof(rio_error),
             "%s: an edited ray or the corrections could not be stored", path);
    fprintf(stderr, "rio_write_sweep_end: %s\n", rio_error);
    rc = -1;
  } else if (access(path, F_OK) == 0 && access(path, W_OK) != 0) {
    /* The Radx writers write a temp file and rename it over the target,
     * which succeeds for a read-only file in a writable directory: refuse
     * rather than replace a file the user made read-only. */
    snprintf(rio_error, sizeof(rio_error),
             "%s: the file is read-only; not replaced", path);
    fprintf(stderr, "rio_write_sweep_end: %s\n", rio_error);
    rc = -1;
  } else {
    char err[768];
    rc = rio_vol_write_inplace(st->vol, path, st->swp_index, err,
                               (int) sizeof(err));
    if (rc < 0) {
      snprintf(rio_error, sizeof(rio_error), "%s: %s", path,
               err[0] ? err : "write failed");
      fprintf(stderr, "rio_write_sweep_end: write failed for %s\n", path);
    }
  }
  if (rc == 0 && st->repacked[0])
    snprintf(rio_notice, sizeof(rio_notice),
             "%s: edited values of %s did not fit the field's packing in the"
             " file; it was rewritten as floating point", base, st->repacked);
  if (rc == 0 && st->hdr_edits)
    rio_header_notice(st, base, nsweeps, has_georef);
  st->repacked[0] = '\0';
  st->hdr_edits = st->hdr_lost = 0;
  /* The written vol is no longer usable (and, if the write failed, no longer
   * what is on disk): always re-read from disk next time. */
  rio_invalidate_read(dgi);
  return rc;
}

const char *rio_last_write_notice(void)
{
  return rio_notice;
}

const char *rio_last_write_error(void)
{
  return rio_error;
}
