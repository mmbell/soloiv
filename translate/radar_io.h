/* radar_io.h — backend-neutral sweep I/O for soloiv.
 *
 * A thin C API that the GUI/editor/perusal code calls instead of touching
 * DORADE- or Radx-specific functions directly. The primary backend is the
 * LROSE libRadx library, bridged in radx_shim.cc (compiled as C++ and exposed
 * extern "C"). A custom netCDF-C backend can slot behind the same interface
 * later (selected by SOLOIV_IO_BACKEND at build time).
 *
 * The interface fills soloiv's existing DGI/DDS structures with scaled int16
 * gate data, identical to the legacy DORADE path, so the render and editor
 * code is reused unchanged.
 */
#ifndef RADAR_IO_H
#define RADAR_IO_H

#ifdef __cplusplus
extern "C" {
#endif

struct dd_general_info;       /* forward decl — defined in dd_general_info.h */
struct dd_file_name_v3;       /* forward decl — defined in dd_files.h        */

/* ------------------------------------------------------------------ *
 *  Format sniffing                                                    *
 * ------------------------------------------------------------------ */
typedef enum { RIO_FMT_UNKNOWN, RIO_FMT_DORADE, RIO_FMT_CFRADIAL } rio_fmt_t;

/* Probe a path by filename/extension (and, where needed, magic bytes). */
rio_fmt_t rio_sniff(const char *path);

/* True if rio_scan should accept this directory entry as a sweep file. */
int rio_filename_is_sweep(const char *name);

/* Should this file be read through the Radx backend (vs the legacy in-tree
 * DORADE parser)? CfRadial is always Radx. DORADE is Radx when built with
 * SOLOIV_DORADE_VIA_RADX, unless the SOLOIV_DORADE_LEGACY env var is set —
 * a runtime escape hatch back to the proven parser. */
int rio_should_use_radx(const char *path);

/* Parse a CfRadial filename into a dd_file_name_v3 (time, radar, ms).
 * Returns >=1 on success (like craack_ddfn), <1 on failure. */
int rio_craack_cfradial(const char *name, struct dd_file_name_v3 *ddfn);

/* ------------------------------------------------------------------ *
 *  High-level DGI-filling reader (dispatched from dd_absorb_*)        *
 * ------------------------------------------------------------------ */

/* Read sweep header for the file named by dgi->directory_name +
 * dgi->sweep_file_name (CfRadial). Fills vold/radd/celv/parm[]/swib/sswb,
 * builds dgi->source_rat, allocates qdat_ptrs, resets the ray cursor.
 * Returns the number of rays in the sweep, or <0 on error. */
int rio_read_header(struct dd_general_info *dgi);

/* Fill ryib/asib/qdat_ptrs for the current cursor ray and advance.
 * Returns >=1 on success, <1 at end-of-sweep / error. */
int rio_read_ray(struct dd_general_info *dgi);

/* Reset the ray cursor to the start of the current sweep (rewind). */
void rio_rewind(struct dd_general_info *dgi);

/* Position the ray cursor at `ray_index` within the current sweep, so the
 * next rio_read_ray returns that ray. Used by the examine widget, which
 * seeks to a specific ray (the legacy path lseeks to a byte offset). */
void rio_seek_ray(struct dd_general_info *dgi, int ray_index);

/* Release the cached Radx volume held for this dgi. */
void rio_close(struct dd_general_info *dgi);

/* Drop the cached input volume (keep the dgi state) so the next read re-opens
 * from disk. Call after an in-place edit overwrites the sweep. */
void rio_invalidate_read(struct dd_general_info *dgi);

/* Multi-sweep CfRadial: sweep count of the loaded volume, and the sweep index
 * the last read returned. Used by sweep navigation to step within a volume. */
int rio_volume_nsweeps(struct dd_general_info *dgi);
int rio_current_sweep(struct dd_general_info *dgi);

/* ------------------------------------------------------------------ *
 *  Write path (dispatched from dd_dump_ray / dd_flush)                *
 * ------------------------------------------------------------------ */

/* Write the current edited ray (qdat_ptrs) back into the cached source
 * RadxVol that rio_read_header/rio_read_ray read it from (read-modify-write).
 * Only field data and the header values marked with rio_mark_header_edit
 * change; everything else stays as read. A field slot whose 8-char name still matches its source field is
 * written under the full Radx name; any other present slot is a new field.
 * Source fields not written for this ray (ignore-field) are removed from it.
 * Returns 1 on success, 0 on failure. */
int rio_write_ray(struct dd_general_info *dgi);

/* Header values an edit has changed in the dgi (the editor's header-value
 * command). rio_write_ray writes back only the values marked here, and of
 * those only the ones that differ from the file; the rest of the geometry
 * and metadata stays exactly as read. */
enum {
  RIO_HDR_NYQUIST   = 1 << 0,    /* radd->eff_unamb_vel      */
  RIO_HDR_FIXED     = 1 << 1,    /* swib->fixed_angle        */
  RIO_HDR_RANGE0    = 1 << 2,    /* celv: first cell         */
  RIO_HDR_SPACING   = 1 << 3,    /* celv: cell spacing       */
  RIO_HDR_LAT       = 1 << 4,    /* radd + asib              */
  RIO_HDR_LON       = 1 << 5,
  RIO_HDR_ALT       = 1 << 6,
  RIO_HDR_AGL       = 1 << 7,    /* asib->altitude_agl       */
  RIO_HDR_SCAN_MODE = 1 << 8,    /* radd->scan_mode          */
  RIO_HDR_IPP1      = 1 << 9,    /* radd->interpulse_per1/2  */
  RIO_HDR_IPP2      = 1 << 10,
  RIO_HDR_TILT      = 1 << 11,   /* asib */
  RIO_HDR_ROTATION  = 1 << 12,
  RIO_HDR_ELEVATION = 1 << 13,   /* ryib */
  RIO_HDR_AZIMUTH   = 1 << 14
};

/* Mark header value(s) `what` (RIO_HDR_*) of the loaded sweep as edited.
 * Lasts until the next header read. No-op for a legacy-DORADE dgi. */
void rio_mark_header_edit(struct dd_general_info *dgi, int what);

/* Write the edited volume over dgi->directory_name + the source file's base
 * name, in the source's own format (CfRadial-1 / CfRadial-2 / DORADE; whole
 * multi-sweep volumes included). Rays of the edited sweep that were never
 * written are dropped. Always drops the read cache afterwards, so the next
 * read re-opens the file. Returns 0 when written, 1 when there was nothing
 * to write, -1 when the write failed (see rio_last_write_error). */
int rio_write_sweep_end(struct dd_general_info *dgi);

/* Why the last rio_write_sweep_end failed: "<path>: <reason>" ("" if it
 * did not). Valid until the next rio_write_sweep_end. */
const char *rio_last_write_error(void);

/* A notice for the user from the last rio_write_sweep_end ("" if none):
 * e.g. a field re-packed as float because an edited value did not fit its
 * integer packing in the file, or a header value the file cannot store. Valid until the next rio_write_sweep_end. */
const char *rio_last_write_notice(void);

/* True if this dgi's sweep is being read through the Radx backend (and so
 * should also be written through it). */
int rio_is_managed(struct dd_general_info *dgi);

/* ------------------------------------------------------------------ *
 *  Neutral C++ shim accessors (implemented in radx_shim.cc)           *
 *  No soloiv structs cross this boundary.                             *
 * ------------------------------------------------------------------ */

typedef void *RioVolH;

typedef struct {
  int    sweep_num;
  int    sweep_mode;     /* Radx::SweepMode_t */
  double fixed_angle;    /* deg */
  int    start_ray;      /* volume ray index of first ray in sweep */
  int    end_ray;        /* volume ray index of last ray in sweep  */
  int    nrays;
} RioSweep;

typedef struct {
  double lat_deg, lon_deg, alt_km;
  char   instrument[32];
  char   scan_name[32];
  int    platform_type;        /* Radx::PlatformType_t */
  int    primary_axis;         /* Radx::PrimaryAxis_t (axis of rotation)   */
  double nyquist_mps;
  double unambig_range_km;
  long   start_time_secs;
  double beam_width_h_deg;     /* radar beam widths (Radx -9999 if absent) */
  double beam_width_v_deg;
  double agl_km;               /* fixed radar's height above ground, or 0 */
} RioRadar;

typedef struct {
  double az_deg, el_deg;
  long   time_secs;
  double nano_secs;
  int    n_gates;
  double start_range_km;
  double gate_spacing_km;
  double nyquist_mps;
  double unambig_range_km;
  int    has_georef;
  double georef_lat, georef_lon, georef_alt_km;
  double heading, roll, pitch, drift, rotation, tilt;   /* airborne, deg */
  double ew_velocity, ns_velocity, vert_velocity;       /* m/s */
  /* Further georef columns; Radx's missing value (-9999) when absent. */
  double altitude_agl_km;
  double ew_wind, ns_wind, vert_wind;                   /* m/s */
  double heading_rate, pitch_rate;                      /* deg/s */
  double ipp1_ms, ipp2_ms;     /* interpulse periods, 0 if absent */
} RioRay;

/* Correction factors, in DORADE CFAC order and units (range in m). */
typedef struct {
  double azimuth, elevation, range, longitude, latitude, pressure_alt;
  double altitude, ew_vel, ns_vel, vert_vel, heading, roll, pitch, drift;
  double rotation, tilt;
} RioCfac;

typedef struct {
  char   name[16];
  char   units[16];
  int    data_type;            /* Radx::DataType_t (SI08/SI16/SI32/FL32...) */
  double scale;                /* native packing: phys = raw*scale + offset */
  double offset;
  float  missing_fl32;
  long   missing_int;          /* native missing value of an integer type */
} RioField;

RioVolH rio_vol_open(const char *path);
void    rio_vol_close(RioVolH vh);
int     rio_vol_nsweeps(RioVolH vh);
int     rio_vol_nrays(RioVolH vh);
int     rio_vol_sweep(RioVolH vh, int sw, RioSweep *out);
int     rio_vol_radar(RioVolH vh, RioRadar *out);
int     rio_vol_ray(RioVolH vh, int rayIdx, RioRay *out);
/* Number of gates of ray rayIdx (rays can differ); -1 on error. */
int     rio_vol_ray_ngates(RioVolH vh, int rayIdx);
int     rio_vol_nfields(RioVolH vh);
int     rio_vol_field(RioVolH vh, int f, RioField *out);
/* Full Radx name of field f (RioField.name may be truncated). */
const char *rio_vol_field_name(RioVolH vh, int f);
int     rio_vol_ray_field_fl32(RioVolH vh, int rayIdx, int f,
                               const float **data_out, int *ngates_out,
                               float *missing_out);
/* The ray's correction factors, else the volume's. 1 found, 0 none, -1 err. */
int     rio_vol_cfac(RioVolH vh, int rayIdx, RioCfac *out);
/* Replace the correction factors of the whole volume. 0 ok, -1 error. */
int     rio_vol_put_cfac(RioVolH vh, const RioCfac *in);

/* ---- Read-modify-write (implemented in radx_shim.cc) ---- */

/* Overwrite (create != 0: or add) field `name` on ray rayIdx from scaled
 * int16 gates q (q = phys * parm_scale + parm_bias, `bad` = deleted). The
 * field keeps its native type/scale; a gate whose original re-quantizes to
 * q[i] keeps its original stored value; gates at or past ngates are left
 * as they are. An edited value the native packing cannot hold re-packs the
 * field as float, vol-wide (returns 2). Data past the ray's own end lengthens
 * the ray (its other fields are padded with missing). 0 ok, 1 absent and !create, -1 err.*/
int  rio_vol_put_ray_field_si16(RioVolH vh, int rayIdx, const char *name,
                                const char *units, int ngates,
                                double parm_scale, double parm_bias,
                                short bad, const short *q, int create);
int  rio_vol_remove_ray_field(RioVolH vh, int rayIdx, const char *name);
void rio_vol_mark_written(RioVolH vh, int rayIdx);

/* Edited header values for one ray, in the units of RioRay / RioRadar.
 * Only the members named by the RIO_HDR_* mask are read. */
typedef struct {
  double nyquist_mps, fixed_angle;
  double start_range_km, gate_spacing_km;
  double lat_deg, lon_deg, alt_km, agl_km;
  double ipp1_ms, ipp2_ms;
  double tilt, rotation, el_deg, az_deg;
  int    sweep_mode;           /* Radx::SweepMode_t */
} RioHeader;

/* Put the header values `what` on ray rayIdx (and on sweep sweep_idx or the
 * volume where the file keeps them there). A value equal, as float, to what
 * the file holds is left alone. Returns the mask of values this file has no
 * place for (0: all stored), or -1 on error. */
int  rio_vol_put_header(RioVolH vh, int rayIdx, int sweep_idx, int what,
                        const RioHeader *hdr);
/* Write the vol over `path` in its source format, dropping the never-written
 * rays of sweep sweep_idx. 0 ok, 1 nothing written, -1 error (Radx's error
 * text in err[errcap], if err). The handle must be closed afterwards. */
int  rio_vol_write_inplace(RioVolH vh, const char *path, int sweep_idx,
                           char *err, int errcap);

/* Radx::DataType_t mirror (must match Radx/Radx.hh ordering). */
enum {
  RIO_SI08 = 0, RIO_SI16, RIO_SI32, RIO_UI08, RIO_UI16, RIO_UI32,
  RIO_FL32, RIO_FL64
};

/* Phase-0 linkage/smoke probe (open + report sweep count). */
int rio_radx_selftest(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* RADAR_IO_H */
