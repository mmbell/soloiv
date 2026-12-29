/* radx_shim.cc — extern "C" bridge from soloiv to the LROSE libRadx library.
 *
 * All sweep I/O (DORADE + CfRadial) is routed through Radx's robust readers.
 * This file is compiled as C++17 against the prebuilt libRadx.a / libNcxx.a
 * and exposes a flat, struct-neutral C API (declared in radar_io.h). It knows
 * nothing about soloiv's DGI/DDS structures — the pure-C layer in radar_io.c
 * consumes these accessors and fills the in-memory structs. No C++ exception
 * is ever allowed to cross the extern "C" boundary.
 */

#include <Radx/RadxFile.hh>
#include <Radx/RadxVol.hh>
#include <Radx/RadxSweep.hh>
#include <Radx/RadxRay.hh>
#include <Radx/RadxField.hh>
#include <Radx/RadxGeoref.hh>
#include <Radx/RadxCfactors.hh>
#include <Radx/NcfRadxFile.hh>
#include <Radx/Cf2RadxFile.hh>
#include <Radx/DoradeRadxFile.hh>
#include <Radx/Radx.hh>

#include <netcdf.h>

#include <cmath>
#include <ctime>

#include <string>
#include <vector>
#include <cstring>

#include "radar_io.h"

/* On-disk format of the file a volume was read from. RadxFile::readFromPath
 * does not record which reader it used, so rio_vol_open sniffs it; the
 * in-place writer (rio_vol_write_inplace) writes the same format back. */
enum { RIO_WFMT_UNKNOWN = 0, RIO_WFMT_CF1, RIO_WFMT_CF2, RIO_WFMT_DORADE };

/* Opaque volume handle: the loaded RadxVol plus cached per-field metadata.
 *
 * The vol is kept in its NATIVE representation: reads never convert a field
 * in place (rio_vol_ray_field_fl32 decodes into `scratch`), and edits are
 * written back in the field's own type/scale/offset. So the vol that
 * rio_vol_open read can be written straight back over the file it came from
 * (read-modify-write) and everything an edit did not touch -- metadata,
 * georeference, calibration, unedited data -- is preserved bit for bit. */
namespace {
struct RioVol {
  RadxVol vol;
  std::vector<std::string> fieldNames;
  std::vector<RioField>    fieldMeta;   // parallel to fieldNames
  int fileFormat = RIO_WFMT_UNKNOWN;
  int ncFormat = -1;                    // RadxFile::netcdf_format_t, -1 = n/a
  std::vector<char> written;            // per vol ray: rio_vol_mark_written
  std::vector<float> scratch;           // rio_vol_ray_field_fl32 output
  bool spent = false;                   // written once: no longer writable
  bool geomEdited = false;              // rio_vol_put_header moved the gates
};

/* Copy a std::string into a fixed char buffer, NUL-terminated. */
void copy_str(char *dst, size_t cap, const std::string &s)
{
  if (cap == 0) return;
  size_t n = s.size() < cap - 1 ? s.size() : cap - 1;
  memcpy(dst, s.data(), n);
  dst[n] = '\0';
}

/* Decode one ray field to fl32 WITHOUT touching the field itself (the vol
 * must stay native for the in-place write). Missing gates become
 * Radx::missingFl32, which is returned in *missing. */
void field_to_fl32(const RadxField *fld, std::vector<float> &out,
                   float *missing)
{
  const size_t n = fld->getNPoints();
  const double s = fld->getScale(), o = fld->getOffset();
  const bool scaled = (s != 1.0 || o != 0.0);
  const float miss = Radx::missingFl32;
  out.resize(n);
  *missing = miss;
  switch (fld->getDataType()) {
    case Radx::FL32: {
      const Radx::fl32 *d = static_cast<const Radx::fl32 *>(fld->getData());
      const Radx::fl32 m = fld->getMissingFl32();
      for (size_t i = 0; i < n; i++) out[i] = (d[i] == m) ? miss : d[i];
      break;
    }
    case Radx::FL64: {
      const Radx::fl64 *d = static_cast<const Radx::fl64 *>(fld->getData());
      const Radx::fl64 m = fld->getMissingFl64();
      for (size_t i = 0; i < n; i++)
        out[i] = (d[i] == m) ? miss : static_cast<float>(d[i]);
      break;
    }
    case Radx::SI32: {
      const Radx::si32 *d = static_cast<const Radx::si32 *>(fld->getData());
      const Radx::si32 m = fld->getMissingSi32();
      for (size_t i = 0; i < n; i++)
        out[i] = (d[i] == m) ? miss
               : (scaled ? static_cast<float>(d[i] * s + o)
                         : static_cast<float>(d[i]));
      break;
    }
    case Radx::SI16: {
      const Radx::si16 *d = static_cast<const Radx::si16 *>(fld->getData());
      const Radx::si16 m = fld->getMissingSi16();
      for (size_t i = 0; i < n; i++)
        out[i] = (d[i] == m) ? miss
               : (scaled ? static_cast<float>(d[i] * s + o)
                         : static_cast<float>(d[i]));
      break;
    }
    case Radx::SI08: {
      const Radx::si08 *d = static_cast<const Radx::si08 *>(fld->getData());
      const Radx::si08 m = fld->getMissingSi08();
      for (size_t i = 0; i < n; i++)
        out[i] = (d[i] == m) ? miss
               : (scaled ? static_cast<float>(d[i] * s + o)
                         : static_cast<float>(d[i]));
      break;
    }
    default: {
      /* Unsigned types are rare; decode through a throw-away copy. */
      RadxField tmp(*fld);
      tmp.convertToFl32();
      const Radx::fl32 *d = tmp.getDataFl32();
      const Radx::fl32 m = tmp.getMissingFl32();
      for (size_t i = 0; i < n; i++) out[i] = (d[i] == m) ? miss : d[i];
      break;
    }
  }
}

/* Sniff the on-disk format: CfRadial-1, then CfRadial-2, then DORADE. */
int sniff_format(const std::string &path, int *ncFormat)
{
  *ncFormat = -1;
  int fmt = RIO_WFMT_UNKNOWN;
  {
    NcfRadxFile f;
    if (f.isCfRadial(path)) fmt = RIO_WFMT_CF1;
  }
  if (fmt == RIO_WFMT_UNKNOWN) {
    Cf2RadxFile f;
    if (f.isCfRadial2(path)) fmt = RIO_WFMT_CF2;
  }
  if (fmt == RIO_WFMT_UNKNOWN) {
    DoradeRadxFile f;
    if (f.isDorade(path)) fmt = RIO_WFMT_DORADE;
  }
  if (fmt == RIO_WFMT_CF1 || fmt == RIO_WFMT_CF2) {
    /* Keep the netCDF flavour: a NETCDF3 CfRadial-1 file stays NETCDF3. */
    int ncid, nf;
    if (nc_open(path.c_str(), NC_NOWRITE, &ncid) == NC_NOERR) {
      if (nc_inq_format(ncid, &nf) == NC_NOERR) {
        switch (nf) {
          case NC_FORMAT_CLASSIC:
            *ncFormat = RadxFile::NETCDF_CLASSIC; break;
          case NC_FORMAT_64BIT_OFFSET:
            *ncFormat = RadxFile::NETCDF_OFFSET_64BIT; break;
          case NC_FORMAT_NETCDF4_CLASSIC:
            *ncFormat = RadxFile::NETCDF4_CLASSIC; break;
          case NC_FORMAT_NETCDF4:
            *ncFormat = RadxFile::NETCDF4; break;
          default: break;
        }
      }
      nc_close(ncid);
    }
  }
  return fmt;
}

/* Work around a libRadx CfRadial-2 reader bug: Cf2RadxFile turns georef_time
 * (seconds since the volume start) into an absolute time using the read
 * volume's start time BEFORE it has been set (_readGeorefVariables runs
 * ahead of _loadReadVolume), i.e. relative to the epoch. Every write would
 * then shift georef_time by -start_time, so an in-place edit would corrupt
 * it. Add the start time back -- but only if that brings the georef times
 * closer to the ray times, so a fixed Radx is left alone. */
void fix_cf2_georef_times(RadxVol &vol)
{
  const time_t start = vol.getStartTimeSecs();
  double before = 0.0, after = 0.0;
  size_t n = 0;
  for (RadxRay *r : vol.getRays()) {
    const RadxGeoref *g = r->getGeoreference();
    if (!g) continue;
    double rt = (double) r->getTimeSecs();
    double gt = (double) g->getTimeSecs();
    before += fabs(gt - rt);
    after += fabs(gt + (double) start - rt);
    n++;
  }
  if (n == 0 || after >= before) return;
  for (RadxRay *r : vol.getRays()) {
    RadxGeoref *g = r->getGeoreference();
    if (g) g->setTimeSecs(g->getTimeSecs() + start);
  }
}

/* Interpulse periods in ms from Radx's PRT and PRT ratio (PRT1 / PRT2).
 * A period that is not there is 0. */
void ray_ipps(const RadxRay *r, double *ipp1, double *ipp2)
{
  const double prt = r->getPrtSec(), ratio = r->getPrtRatio();
  *ipp1 = prt > 0 ? prt * 1000.0 : 0.0;
  *ipp2 = 0.0;
  if (prt > 0 && ratio > 0 &&
      (ratio != 1.0 || r->getPrtMode() != Radx::PRT_MODE_FIXED))
    *ipp2 = prt / ratio * 1000.0;
}

/* The dgi holds header values as float: does the edited one differ? */
bool hdr_differs(double in_file, double edited)
{
  return static_cast<float>(in_file) != static_cast<float>(edited);
}

/* Native metadata of field `name`, as captured at open (NULL if new). */
const RioField *native_meta(const RioVol *h, const std::string &name)
{
  for (size_t i = 0; i < h->fieldNames.size(); i++)
    if (h->fieldNames[i] == name) return &h->fieldMeta[i];
  return nullptr;
}

/* Would storing the changed gates of q[] in fld's integer packing overflow
 * it (or collide with its missing value)? False for float fields. */
bool int_packing_overflows(const RadxField *fld, const short *q,
                           const std::vector<char> &changed, size_t nq,
                           short bad, double parm_bias, double pscale)
{
  long long lo, hi, miss;
  switch (fld->getDataType()) {
    case Radx::SI08:
      lo = -128; hi = 127; miss = fld->getMissingSi08(); break;
    case Radx::SI16:
      lo = -32768; hi = 32767; miss = fld->getMissingSi16(); break;
    case Radx::SI32:
      lo = -2147483648LL; hi = 2147483647LL; miss = fld->getMissingSi32();
      break;
    default:
      return false;
  }
  const double s = fld->getScale() != 0.0 ? fld->getScale() : 1.0;
  const double o = fld->getOffset();
  for (size_t i = 0; i < nq; i++) {
    if (!changed[i] || q[i] == bad) continue;
    double iv = floor(((q[i] - parm_bias) / pscale - o) / s + 0.5);
    if (iv < (double) lo || iv > (double) hi || iv == (double) miss)
      return true;
  }
  return false;
}

/* Re-pack field `name` as float type `wide` on every ray of the volume, and
 * make that its native representation from now on (so the in-place write
 * keeps it). Every stored value converts without loss. */
void widen_field(RioVol *h, const std::string &name, Radx::DataType_t wide)
{
  for (RadxRay *r : h->vol.getRays()) {
    RadxField *f = r->getField(name);
    if (!f) continue;
    if (wide == Radx::FL64) f->convertToFl64(); else f->convertToFl32();
  }
  for (size_t i = 0; i < h->fieldNames.size(); i++) {
    if (h->fieldNames[i] != name) continue;
    RioField &fm = h->fieldMeta[i];
    fm.data_type = static_cast<int>(wide);
    fm.scale = 1.0;
    fm.offset = 0.0;
    fm.missing_fl32 = Radx::missingFl32;
    fm.missing_int = 0;
  }
}
/* The scale DoradeRadxFile writes a field with (its _getScale, private in
 * libRadx: chosen from the name, bias always 0, always 16-bit). */
double dorade_write_scale(const std::string &name)
{
  std::string lc;
  for (char c : name) lc += (char) tolower((unsigned char) c);
  if (lc.find("rho") != std::string::npos) return 0.0001;
  if (lc.find("ncp") != std::string::npos) return 0.0001;
  if (lc.find("sqi") != std::string::npos) return 0.0001;
  if (lc.find("kdp") != std::string::npos) return 0.001;
  if (lc.find("phi") != std::string::npos) return 0.02;
  return 0.01;
}

/* The Radx DORADE writer re-packs every field at dorade_write_scale and
 * replaces the original file, so writing is lossless only if each field is
 * already stored exactly that way. Returns false (with the reason in `why`)
 * for the first field that is not. */
bool dorade_rewrite_lossless(const RioVol *h, std::string &why)
{
  for (const RioField &fm : h->fieldMeta) {
    if (fm.data_type < 0) continue;
    const double ws = dorade_write_scale(fm.name);
    const bool si16 = fm.data_type == (int) Radx::SI16;
    const bool same_scale = std::fabs(fm.scale - ws) <= 1e-6 * ws;
    const bool no_bias = std::fabs(fm.offset) <= 1e-9;
    if (si16 && same_scale && no_bias) continue;
    char buf[512];
    snprintf(buf, sizeof(buf),
             "field %s is stored as %s scale %g bias %g, but the Radx DORADE "
             "writer would store it as 16-bit scale %g bias 0, changing "
             "data in the file; not replaced. To edit this file with the "
             "native DORADE writer, run soloiv with SOLOIV_DORADE_LEGACY=1",
             fm.name, si16 ? "16-bit" : "non-16-bit", fm.scale, fm.offset,
             ws);
    why = buf;
    return false;
  }
  return true;
}
} // namespace

extern "C" {

/* ---- Phase-0 smoke probe (kept for test_radx_smoke) ---------------------- */
int rio_radx_selftest(const char *path)
{
  if (path == nullptr) return -1;
  try {
    RadxFile f;
    RadxVol vol;
    if (f.readFromPath(std::string(path), vol) != 0) return -1;
    vol.loadSweepInfoFromRays();
    return static_cast<int>(vol.getNSweeps());
  } catch (...) {
    return -2;
  }
}

/* ---- Volume open / close ------------------------------------------------- */

RioVolH rio_vol_open(const char *path)
{
  if (path == nullptr) return nullptr;
  try {
    RioVol *h = new RioVol();
    RadxFile f;
    if (f.readFromPath(std::string(path), h->vol) != 0) {
      delete h;
      return nullptr;
    }
    h->vol.loadSweepInfoFromRays();
    h->fileFormat = sniff_format(std::string(path), &h->ncFormat);
    if (h->fileFormat == RIO_WFMT_CF2)
      fix_cf2_georef_times(h->vol);
    h->written.assign(h->vol.getNRays(), 0);

    /* Capture per-field metadata once, from the first ray that carries each
     * unique field. */
    h->fieldNames = h->vol.getUniqueFieldNameList();
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    for (const std::string &name : h->fieldNames) {
      RioField fm;
      memset(&fm, 0, sizeof(fm));
      copy_str(fm.name, sizeof(fm.name), name);
      fm.data_type = -1;
      for (RadxRay *r : rays) {
        RadxField *fld = r->getField(name);
        if (!fld) continue;
        copy_str(fm.units, sizeof(fm.units), fld->getUnits());
        fm.data_type    = static_cast<int>(fld->getDataType());
        fm.scale        = fld->getScale();
        fm.offset       = fld->getOffset();
        fm.missing_fl32 = fld->getMissingFl32();
        switch (fld->getDataType()) {
          case Radx::SI08: fm.missing_int = fld->getMissingSi08(); break;
          case Radx::SI16: fm.missing_int = fld->getMissingSi16(); break;
          case Radx::SI32: fm.missing_int = fld->getMissingSi32(); break;
          default:         fm.missing_int = 0; break;
        }
        break;
      }
      h->fieldMeta.push_back(fm);
    }
    return static_cast<RioVolH>(h);
  } catch (...) {
    return nullptr;
  }
}

void rio_vol_close(RioVolH vh)
{
  if (!vh) return;
  try {
    delete static_cast<RioVol *>(vh);
  } catch (...) {
  }
}

int rio_vol_nsweeps(RioVolH vh)
{
  if (!vh) return -1;
  try { return static_cast<int>(static_cast<RioVol *>(vh)->vol.getNSweeps()); }
  catch (...) { return -1; }
}

int rio_vol_nrays(RioVolH vh)
{
  if (!vh) return -1;
  try { return static_cast<int>(static_cast<RioVol *>(vh)->vol.getNRays()); }
  catch (...) { return -1; }
}

/* ---- Sweep info ---------------------------------------------------------- */

int rio_vol_sweep(RioVolH vh, int sw, RioSweep *out)
{
  if (!vh || !out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    const std::vector<RadxSweep *> &sweeps = h->vol.getSweeps();
    if (sw < 0 || sw >= (int)sweeps.size()) return -1;
    const RadxSweep *s = sweeps[sw];
    out->sweep_num   = s->getSweepNumber();
    out->sweep_mode  = static_cast<int>(s->getSweepMode());
    out->fixed_angle = s->getFixedAngleDeg();
    out->start_ray   = static_cast<int>(s->getStartRayIndex());
    out->end_ray     = static_cast<int>(s->getEndRayIndex());
    out->nrays       = static_cast<int>(s->getNRays());
    return 0;
  } catch (...) { return -1; }
}

/* ---- Radar / platform / volume info -------------------------------------- */

int rio_vol_radar(RioVolH vh, RioRadar *out)
{
  if (!vh || !out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    RadxVol &v = h->vol;
    memset(out, 0, sizeof(*out));
    out->lat_deg = v.getLatitudeDeg();
    out->lon_deg = v.getLongitudeDeg();
    out->alt_km  = v.getAltitudeKm();
    copy_str(out->instrument, sizeof(out->instrument), v.getInstrumentName());
    copy_str(out->scan_name,  sizeof(out->scan_name),  v.getScanName());
    out->platform_type   = static_cast<int>(v.getPlatformType());
    out->primary_axis    = static_cast<int>(v.getPrimaryAxis());
    out->start_time_secs = static_cast<long>(v.getStartTimeSecs());
    /* Nyquist / unambiguous range are per-ray in Radx; take the first ray's
     * as a volume-level representative (matches DORADE's single radd value). */
    const std::vector<RadxRay *> &rays = v.getRays();
    if (!rays.empty()) {
      out->nyquist_mps      = rays[0]->getNyquistMps();
      out->unambig_range_km = rays[0]->getUnambigRangeKm();
    }
    out->beam_width_h_deg = v.getRadarBeamWidthDegH();
    out->beam_width_v_deg = v.getRadarBeamWidthDegV();
    out->agl_km = v.getSensorHtAglM() > 0 ? v.getSensorHtAglM() / 1000.0 : 0.0;
    return 0;
  } catch (...) { return -1; }
}

/* ---- Ray info ------------------------------------------------------------ */

/* Radx fills an absent altitude variable with missingMetaDouble (-9999) in
 * metres and then scales it to km, so it arrives as -9.999: map that back to
 * the plain missing value the C side tests for (no real altitude is 10 km
 * below the surface). */
static double rio_km_meta(double km)
{
  return km <= Radx::missingMetaDouble / 1000.0 + 1e-6
    ? Radx::missingMetaDouble : km;
}

int rio_vol_ray(RioVolH vh, int rayIdx, RioRay *out)
{
  if (!vh || !out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    const RadxRay *r = rays[rayIdx];
    memset(out, 0, sizeof(*out));
    out->az_deg          = r->getAzimuthDeg();
    out->el_deg          = r->getElevationDeg();
    out->time_secs       = static_cast<long>(r->getTimeSecs());
    out->nano_secs       = r->getNanoSecs();
    out->n_gates         = static_cast<int>(r->getNGates());
    out->start_range_km  = r->getStartRangeKm();
    out->gate_spacing_km = r->getGateSpacingKm();
    out->nyquist_mps     = r->getNyquistMps();
    out->unambig_range_km= r->getUnambigRangeKm();
    ray_ipps(r, &out->ipp1_ms, &out->ipp2_ms);
    const RadxGeoref *g  = r->getGeoreference();
    if (g) {
      out->has_georef   = 1;
      out->georef_lat   = g->getLatitude();
      out->georef_lon   = g->getLongitude();
      out->georef_alt_km= rio_km_meta(g->getAltitudeKmMsl());
      out->heading      = g->getHeading();
      out->roll         = g->getRoll();
      out->pitch        = g->getPitch();
      out->drift        = g->getDrift();
      out->rotation     = g->getRotation();
      out->tilt         = g->getTilt();
      out->ew_velocity  = g->getEwVelocity();
      out->ns_velocity  = g->getNsVelocity();
      out->vert_velocity= g->getVertVelocity();
      out->altitude_agl_km = rio_km_meta(g->getAltitudeKmAgl());
      out->ew_wind      = g->getEwWind();
      out->ns_wind      = g->getNsWind();
      out->vert_wind    = g->getVertWind();
      out->heading_rate = g->getHeadingRate();
      out->pitch_rate   = g->getPitchRate();
    }
    return 0;
  } catch (...) { return -1; }
}

int rio_vol_ray_ngates(RioVolH vh, int rayIdx)
{
  if (!vh) return -1;
  try {
    const std::vector<RadxRay *> &rays = static_cast<RioVol *>(vh)->vol.getRays();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    return static_cast<int>(rays[rayIdx]->getNGates());
  } catch (...) { return -1; }
}

/* ---- Fields -------------------------------------------------------------- */

int rio_vol_nfields(RioVolH vh)
{
  if (!vh) return -1;
  try { return (int)static_cast<RioVol *>(vh)->fieldNames.size(); }
  catch (...) { return -1; }
}

int rio_vol_field(RioVolH vh, int f, RioField *out)
{
  if (!vh || !out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (f < 0 || f >= (int)h->fieldMeta.size()) return -1;
    *out = h->fieldMeta[f];
    return 0;
  } catch (...) { return -1; }
}

/* Full (untruncated) Radx name of field index `f`, or NULL. The pointer is
 * valid until rio_vol_close(). */
const char *rio_vol_field_name(RioVolH vh, int f)
{
  if (!vh) return nullptr;
  RioVol *h = static_cast<RioVol *>(vh);
  if (f < 0 || f >= (int)h->fieldNames.size()) return nullptr;
  return h->fieldNames[f].c_str();
}

/* Fetch one ray's data for field index `f` as fl32. Returns 0 and fills
 * data_out, ngates_out and missing_out on success, -1 if the ray lacks the
 * field (caller fills all-bad). The data is decoded into a per-volume
 * scratch buffer -- the field itself is left in its native type -- so the
 * pointer is valid only until the next call on this volume. */
int rio_vol_ray_field_fl32(RioVolH vh, int rayIdx, int f,
                           const float **data_out, int *ngates_out,
                           float *missing_out)
{
  if (!vh || !data_out || !ngates_out || !missing_out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    if (f < 0 || f >= (int)h->fieldNames.size()) return -1;
    RadxField *fld = rays[rayIdx]->getField(h->fieldNames[f]);
    if (!fld) return -1;
    field_to_fl32(fld, h->scratch, missing_out);
    *data_out    = h->scratch.data();
    *ngates_out  = static_cast<int>(h->scratch.size());
    return 0;
  } catch (...) { return -1; }
}

/* ---- Correction factors -------------------------------------------------- */

/* The ray's own correction factors if it carries any, else the volume's.
 * Returns 1 if factors were found, 0 if neither has any (out zeroed), -1 on
 * error. */
int rio_vol_cfac(RioVolH vh, int rayIdx, RioCfac *out)
{
  if (!vh || !out) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    memset(out, 0, sizeof(*out));
    const RadxCfactors *cf = nullptr;
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    if (rayIdx >= 0 && rayIdx < (int)rays.size())
      cf = rays[rayIdx]->getCfactors();
    if (!cf) cf = h->vol.getCfactors();
    if (!cf) return 0;
    out->azimuth      = cf->getAzimuthCorr();
    out->elevation    = cf->getElevationCorr();
    out->range        = cf->getRangeCorr();
    out->longitude    = cf->getLongitudeCorr();
    out->latitude     = cf->getLatitudeCorr();
    out->pressure_alt = cf->getPressureAltCorr();
    out->altitude     = cf->getAltitudeCorr();
    out->ew_vel       = cf->getEwVelCorr();
    out->ns_vel       = cf->getNsVelCorr();
    out->vert_vel     = cf->getVertVelCorr();
    out->heading      = cf->getHeadingCorr();
    out->roll         = cf->getRollCorr();
    out->pitch        = cf->getPitchCorr();
    out->drift        = cf->getDriftCorr();
    out->rotation     = cf->getRotationCorr();
    out->tilt         = cf->getTiltCorr();
    return 1;
  } catch (...) { return -1; }
}

int rio_vol_put_cfac(RioVolH vh, const RioCfac *in)
{
  if (!vh || !in) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (h->spent) return -1;
    RadxCfactors cf;
    cf.setAzimuthCorr(in->azimuth);
    cf.setElevationCorr(in->elevation);
    /* RadxCfactors.hh says km, but every Radx reader and writer passes the
     * file's metres through */
    cf.setRangeCorr(in->range);
    cf.setLongitudeCorr(in->longitude);
    cf.setLatitudeCorr(in->latitude);
    cf.setPressureAltCorr(in->pressure_alt);
    cf.setAltitudeCorr(in->altitude);
    cf.setEwVelCorr(in->ew_vel);
    cf.setNsVelCorr(in->ns_vel);
    cf.setVertVelCorr(in->vert_vel);
    cf.setHeadingCorr(in->heading);
    cf.setRollCorr(in->roll);
    cf.setPitchCorr(in->pitch);
    cf.setDriftCorr(in->drift);
    cf.setRotationCorr(in->rotation);
    cf.setTiltCorr(in->tilt);
    h->vol.setCfactors(cf);
    for (RadxRay *r : h->vol.getRays())
      if (r->getCfactors()) r->setCfactors(cf);
    return 0;
  } catch (...) { return -1; }
}

/* ====================================================================== *
 *  Write path: read-modify-write of the volume rio_vol_open read.         *
 *                                                                         *
 *  The editor writes each edited ray's int16 data back into the SAME      *
 *  RadxVol (rio_vol_put_ray_field_si16 / rio_vol_remove_ray_field /       *
 *  rio_vol_mark_written), and rio_vol_write_inplace then writes that vol  *
 *  over the original path in the original format. Radx writes a tmp file  *
 *  and renames it over the target, so the replacement is atomic.          *
 * ====================================================================== */

/* Overwrite (or, with `create`, add) field `name` on ray `rayIdx` from the
 * editor's scaled int16 gates q[] (q = phys * parm_scale + parm_bias; `bad`
 * marks a deleted gate -- the soloii convention).
 *
 * An existing field keeps its native type, scale and offset. A gate whose
 * original value re-quantizes (exactly as rio_read_ray does) to q[i] keeps
 * its original stored value untouched, so unedited gates -- and with them
 * whole unedited float fields -- stay bit-exact. A field the ray lacks is
 * created as SI16 (Radx scale 1/parm_scale, offset -parm_bias/parm_scale) --
 * unless it is a source field and the edit left it all deleted.
 *
 * An edited value an integer field's packing cannot hold (out of range, or
 * landing on its missing value) is not dropped: the field is re-packed as
 * FL32 (FL64 for SI32) on every ray of the volume, which holds every stored
 * value exactly, and the in-place write keeps that representation.
 * Returns 0 on success, 2 on success when the field was re-packed so,
 * 1 if the field is absent and !create, -1 on error. */
int rio_vol_put_ray_field_si16(RioVolH vh, int rayIdx, const char *name,
                               const char *units, int ngates,
                               double parm_scale, double parm_bias,
                               short bad, const short *q, int create)
{
  if (!vh || !name || !q || ngates < 0) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (h->spent) return -1;
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    RadxRay *ray = rays[rayIdx];
    /* The editor's rays are all as long as the sweep's longest. Data it put
     * past the end of this one (assign-value, say) makes the ray longer. */
    int used = ngates;
    while (used > 0 && q[used - 1] == bad) used--;
    if ((size_t) used > ray->getNGates()) {
      ray->setDataLocal();              /* growing needs the ray's own copy */
      ray->setNGates((size_t) used);
    }
    const std::string fname(name);
    RadxField *fld = ray->getField(fname);
    const double pscale = parm_scale != 0.0 ? parm_scale : 1.0;

    if (!fld) {
      if (!create) return 1;
      size_t nr = ray->getNGates();
      /* A source field this ray lacks (e.g. a CfRadial-2 sweep group
       * without it) reaches the editor as all-deleted: add it only if the
       * edit actually put data there. A field new to the volume (a copy to
       * a new name) is always created. */
      if (native_meta(h, fname)) {
        bool data = false;
        for (size_t i = 0; i < nr && (int)i < ngates && !data; i++)
          data = q[i] != bad;
        if (!data) return 0;
      }
      /* A new field: SI16 straight from the editor's buffer, sized to the
       * ray (editor commands never change the gate count). */
      std::vector<Radx::si16> buf(nr, static_cast<Radx::si16>(bad));
      for (size_t i = 0; i < nr && (int)i < ngates; i++) buf[i] = q[i];
      ray->addField(fname, units ? std::string(units) : std::string(),
                    nr, static_cast<Radx::si16>(bad), buf.data(),
                    1.0 / pscale, -parm_bias / pscale, true /* copy */);
      return 0;
    }

    /* Original values, decoded the way the reader decoded them. */
    std::vector<float> orig;
    float miss;
    field_to_fl32(fld, orig, &miss);
    const size_t n = orig.size();

    /* Which gates did the edit change? Only the first ngates are the
     * editor's: the dgi is sized from the sweep's first ray (and capped at
     * MAXCVGATES), so a longer ray's gates past ngates were never read into
     * q[] -- leave them exactly as they are. */
    const size_t nq = (size_t) ngates < n ? (size_t) ngates : n;
    std::vector<char> changed(n, 0);
    bool any = false;
    for (size_t i = 0; i < nq; i++) {
      short was;
      float v = orig[i];
      if (v == miss || !std::isfinite(v)) {
        was = bad;
      } else {
        double sq = floor(v * parm_scale + parm_bias + 0.5);
        if (sq >  32767.0) sq =  32767.0;
        if (sq < -32767.0) sq = -32767.0;
        was = static_cast<short>(sq);
      }
      if (q[i] != was) { changed[i] = 1; any = true; }
    }
    if (!any) return 0;

    fld->setDataLocal();
    Radx::DataType_t dt = fld->getDataType();
    if (dt != Radx::FL32 && dt != Radx::FL64 && dt != Radx::SI32 &&
        dt != Radx::SI16 && dt != Radx::SI08) {
      /* Unsigned: edit as fl32; rio_vol_write_inplace repacks it. */
      fld->convertToFl32();
      dt = Radx::FL32;
    }

    /* An edited value the field's integer packing cannot hold (an SI08
     * field, or a tightly scaled one) must not be lost: re-pack the field
     * as float across the whole volume, which keeps every stored value. */
    int rc = 0;
    if (int_packing_overflows(fld, q, changed, nq, bad, parm_bias, pscale)) {
      Radx::DataType_t wide = dt == Radx::SI32 ? Radx::FL64 : Radx::FL32;
      widen_field(h, fname, wide);
      fprintf(stderr, "rio: edited %s values do not fit its %s packing; "
              "field rewritten as %s\n", fname.c_str(),
              Radx::dataTypeToStr(dt).c_str(),
              Radx::dataTypeToStr(wide).c_str());
      fld = ray->getField(fname);
      dt = wide;
      rc = 2;
    }

    const double s = fld->getScale() != 0.0 ? fld->getScale() : 1.0;
    const double o = fld->getOffset();
    for (size_t i = 0; i < nq; i++) {
      if (!changed[i]) continue;
      short now = q[i];
      bool isbad = (now == bad);
      double phys = (now - parm_bias) / pscale;
      switch (dt) {
        case Radx::FL32:
          fld->getDataFl32()[i] = isbad ? fld->getMissingFl32()
                                        : static_cast<Radx::fl32>(phys);
          break;
        case Radx::FL64:
          fld->getDataFl64()[i] = isbad ? fld->getMissingFl64() : phys;
          break;
        case Radx::SI32:
          fld->getDataSi32()[i] = isbad ? fld->getMissingSi32()
            : static_cast<Radx::si32>(floor((phys - o) / s + 0.5));
          break;
        case Radx::SI16:
          fld->getDataSi16()[i] = isbad ? fld->getMissingSi16()
            : static_cast<Radx::si16>(floor((phys - o) / s + 0.5));
          break;
        case Radx::SI08:
          fld->getDataSi08()[i] = isbad ? fld->getMissingSi08()
            : static_cast<Radx::si08>(floor((phys - o) / s + 0.5));
          break;
        default:
          break;
      }
    }
    return rc;
  } catch (...) { return -1; }
}

/* Remove field `name` from ray `rayIdx` (editor ignore-field). 0 ok. */
int rio_vol_remove_ray_field(RioVolH vh, int rayIdx, const char *name)
{
  if (!vh || !name) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (h->spent) return -1;
    const std::vector<RadxRay *> &rays = h->vol.getRays();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    if (!rays[rayIdx]->getField(std::string(name))) return 0;
    return rays[rayIdx]->removeField(std::string(name)) == 0 ? 0 : -1;
  } catch (...) { return -1; }
}

/* Edited header values (see radar_io.h). Correction factors are kept apart
 * in the file and are not touched: these are the raw, uncorrected values. */
int rio_vol_put_header(RioVolH vh, int rayIdx, int sweep_idx, int what,
                       const RioHeader *hdr)
{
  if (!vh || !hdr) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (h->spent) return -1;
    RadxVol &v = h->vol;
    const std::vector<RadxRay *> &rays = v.getRays();
    const std::vector<RadxSweep *> &sweeps = v.getSweeps();
    if (rayIdx < 0 || rayIdx >= (int)rays.size()) return -1;
    if (sweep_idx < 0 || sweep_idx >= (int)sweeps.size()) return -1;
    RadxRay *r = rays[rayIdx];
    RadxSweep *sw = sweeps[sweep_idx];
    RadxGeoref *g = r->getGeoreference();
    const bool dorade = h->fileFormat == RIO_WFMT_DORADE;
    /* With a georeference on the rays, CfRadial has no other location (the
     * reader derives the volume's from the first ray); DORADE has both. */
    const bool vol_loc = !g || dorade || sweep_idx == 0;
    int lost = 0;

    if ((what & RIO_HDR_NYQUIST) &&
        hdr_differs(r->getNyquistMps(), hdr->nyquist_mps))
      r->setNyquistMps(hdr->nyquist_mps);
    if (what & RIO_HDR_FIXED) {
      /* on the rays too: Radx rebuilds sweeps from them */
      if (hdr_differs(r->getFixedAngleDeg(), hdr->fixed_angle))
        r->setFixedAngleDeg(hdr->fixed_angle);
      if (hdr_differs(sw->getFixedAngleDeg(), hdr->fixed_angle))
        sw->setFixedAngleDeg(hdr->fixed_angle);
    }
    if (what & RIO_HDR_SCAN_MODE) {
      const Radx::SweepMode_t m =
        static_cast<Radx::SweepMode_t>(hdr->sweep_mode);
      const Radx::PlatformType_t p = v.getPlatformType();
      if (dorade && (m == Radx::SWEEP_MODE_POINTING ||
                     p == Radx::PLATFORM_TYPE_AIRCRAFT ||
                     p == Radx::PLATFORM_TYPE_AIRCRAFT_FORE ||
                     p == Radx::PLATFORM_TYPE_AIRCRAFT_AFT ||
                     p == Radx::PLATFORM_TYPE_AIRCRAFT_TAIL)) {
        /* the writer turns pointing into manual, and always marks these
         * platforms AIR */
        lost |= RIO_HDR_SCAN_MODE;
      } else {
        r->setSweepMode(m);
        sw->setSweepMode(m);
      }
    }
    if (what & (RIO_HDR_RANGE0 | RIO_HDR_SPACING)) {
      double r0 = r->getStartRangeKm(), gs = r->getGateSpacingKm();
      if ((what & RIO_HDR_RANGE0) && hdr_differs(r0, hdr->start_range_km))
        r0 = hdr->start_range_km;
      if ((what & RIO_HDR_SPACING) && hdr_differs(gs, hdr->gate_spacing_km))
        gs = hdr->gate_spacing_km;
      if (r0 != r->getStartRangeKm() || gs != r->getGateSpacingKm()) {
        r->setRangeGeom(r0, gs);
        h->geomEdited = true;
      }
    }

    if (what & RIO_HDR_LAT) {
      if (g && hdr_differs(g->getLatitude(), hdr->lat_deg))
        g->setLatitude(hdr->lat_deg);
      if (vol_loc && hdr_differs(v.getLatitudeDeg(), hdr->lat_deg))
        v.setLatitudeDeg(hdr->lat_deg);
    }
    if (what & RIO_HDR_LON) {
      if (g && hdr_differs(g->getLongitude(), hdr->lon_deg))
        g->setLongitude(hdr->lon_deg);
      if (vol_loc && hdr_differs(v.getLongitudeDeg(), hdr->lon_deg))
        v.setLongitudeDeg(hdr->lon_deg);
    }
    if (what & RIO_HDR_ALT) {
      if (g && hdr_differs(g->getAltitudeKmMsl(), hdr->alt_km))
        g->setAltitudeKmMsl(hdr->alt_km);
      if (vol_loc && hdr_differs(v.getAltitudeKm(), hdr->alt_km))
        v.setAltitudeKm(hdr->alt_km);
    }
    if (what & RIO_HDR_AGL) {
      if (g) {
        if (hdr_differs(g->getAltitudeKmAgl(), hdr->agl_km))
          g->setAltitudeKmAgl(hdr->agl_km);
      } else if (dorade) {
        lost |= RIO_HDR_AGL;            /* only in the platform block */
      } else if (hdr_differs(v.getSensorHtAglM() / 1000.0, hdr->agl_km)) {
        v.setSensorHtAglM(hdr->agl_km * 1000.0);
      }
    }
    if (what & RIO_HDR_TILT) {
      if (!g) lost |= RIO_HDR_TILT;
      else if (hdr_differs(g->getTilt(), hdr->tilt)) g->setTilt(hdr->tilt);
    }
    if (what & RIO_HDR_ROTATION) {
      if (!g) lost |= RIO_HDR_ROTATION;
      else if (hdr_differs(g->getRotation(), hdr->rotation))
        g->setRotation(hdr->rotation);
    }
    if ((what & RIO_HDR_ELEVATION) &&
        hdr_differs(r->getElevationDeg(), hdr->el_deg))
      r->setElevationDeg(hdr->el_deg);
    if ((what & RIO_HDR_AZIMUTH) &&
        hdr_differs(r->getAzimuthDeg(), hdr->az_deg))
      r->setAzimuthDeg(hdr->az_deg);

    if (what & (RIO_HDR_IPP1 | RIO_HDR_IPP2)) {
      double p1, p2;
      ray_ipps(r, &p1, &p2);
      const bool had2 = p2 > 0;
      if ((what & RIO_HDR_IPP1) && hdr_differs(p1, hdr->ipp1_ms)) {
        p1 = hdr->ipp1_ms;
        r->setPrtSec(p1 / 1000.0);
      }
      if (what & RIO_HDR_IPP2) {
        /* DORADE keeps a second period only for a multi-PRT sweep, and the
         * ratio needs a first one */
        if ((dorade && r->getPrtMode() == Radx::PRT_MODE_FIXED) || p1 <= 0)
          lost |= RIO_HDR_IPP2;
        else
          p2 = hdr->ipp2_ms;
      }
      if (!(lost & RIO_HDR_IPP2) && ((what & RIO_HDR_IPP2) || had2) &&
          p1 > 0 && p2 > 0 && hdr_differs(r->getPrtRatio(), p1 / p2))
        r->setPrtRatio(p1 / p2);
    }
    return lost;
  } catch (...) { return -1; }
}

/* Record that ray `rayIdx` was written by the editor this pass. */
void rio_vol_mark_written(RioVolH vh, int rayIdx)
{
  if (!vh) return;
  RioVol *h = static_cast<RioVol *>(vh);
  if (rayIdx >= 0 && rayIdx < (int)h->written.size())
    h->written[rayIdx] = 1;
}

/* Write the (edited) volume back over `path`, in the format it was read in.
 *
 *  1. Rays of sweep `sweep_idx` that were never written are dropped: the
 *     editor drops a ray by not dumping it (Examine "ignore ray"). Other
 *     sweeps of a multi-sweep volume are kept whole.
 *  2. Any field left in a non-native representation is repacked to the
 *     type/scale/offset/missing value it was read with.
 *  3. The vol is written with the sniffed format and netCDF flavour to the
 *     exact path (Radx writes a tmp file and renames it into place).
 *
 * Returns 0 on success, 1 if no ray of the sweep was written (nothing is
 * written), -1 on error (the Radx error text is copied to err). After this call the handle must be closed, not
 * reused: the writers reorganise the vol's field storage. */
int rio_vol_write_inplace(RioVolH vh, const char *path, int sweep_idx,
                          char *err, int errcap)
{
  if (err && errcap > 0) err[0] = '\0';
  if (!vh || !path) return -1;
  try {
    RioVol *h = static_cast<RioVol *>(vh);
    if (h->spent) return -1;
    if (h->fileFormat == RIO_WFMT_UNKNOWN) return -1;
    if (h->fileFormat == RIO_WFMT_DORADE) {
      std::string why;
      if (!dorade_rewrite_lossless(h, why)) {
        fprintf(stderr, "rio_vol_write_inplace: %s\n", why.c_str());
        if (err && errcap > 0) copy_str(err, (size_t) errcap, why);
        return -1;
      }
    }
    RadxVol &v = h->vol;
    const std::vector<RadxSweep *> &sweeps = v.getSweeps();
    if (sweep_idx < 0 || sweep_idx >= (int)sweeps.size()) return -1;

    /* 1. drop the sweep's unwritten rays */
    size_t r0 = sweeps[sweep_idx]->getStartRayIndex();
    size_t r1 = sweeps[sweep_idx]->getEndRayIndex();
    const std::vector<RadxRay *> &rays = v.getRays();
    size_t nkeep = 0, ndrop = 0;
    for (size_t i = 0; i < rays.size(); i++) {
      bool inswp = (i >= r0 && i <= r1);
      bool drop = inswp && !(i < h->written.size() && h->written[i]);
      rays[i]->setUtilityFlag(drop);
      if (inswp) { if (drop) ndrop++; else nkeep++; }
    }
    if (nkeep == 0) {
      for (size_t i = 0; i < rays.size(); i++) rays[i]->setUtilityFlag(false);
      return 1;
    }
    if (ndrop > 0) v.removeFlaggedRays();
    for (size_t i = 0; i < v.getRays().size(); i++)
      v.getRays()[i]->setUtilityFlag(false);

    /* the volume's own range geometry is the rays' predominant one, as the
     * readers set it */
    if (h->geomEdited) {
      double r0, gs;
      v.getPredomRayGeom(r0, gs);
      v.setRangeGeom(r0, gs);
    }

    /* 2. repack anything not in its native representation */
    for (RadxRay *ray : v.getRays()) {
      for (RadxField *fld : ray->getFields()) {
        const RioField *nm = native_meta(h, fld->getName());
        if (!nm || nm->data_type < 0) continue;      /* new field: SI16 */
        Radx::DataType_t nt = static_cast<Radx::DataType_t>(nm->data_type);
        if (fld->getDataType() == nt) continue;
        fld->convertToType(nt, nm->scale, nm->offset);
        if (nt == Radx::SI16)
          fld->setMissingSi16(static_cast<Radx::si16>(nm->missing_int));
        else if (nt == Radx::SI08)
          fld->setMissingSi08(static_cast<Radx::si08>(nm->missing_int));
        else if (nt == Radx::SI32)
          fld->setMissingSi32(static_cast<Radx::si32>(nm->missing_int));
        else if (nt == Radx::FL32)
          fld->setMissingFl32(nm->missing_fl32);
      }
    }

    /* The CfRadial-1 writer lays rays of different lengths out by the counts
     * kept on the volume, which are as they were read. */
    v.setPackingFromRays();

    /* 3. write with the format it was read in, to the exact path */
    RadxFile f;
    switch (h->fileFormat) {
      case RIO_WFMT_CF1: f.setFileFormat(RadxFile::FILE_FORMAT_CFRADIAL); break;
      case RIO_WFMT_CF2: f.setFileFormat(RadxFile::FILE_FORMAT_CFRADIAL2); break;
      default:           f.setFileFormat(RadxFile::FILE_FORMAT_DORADE); break;
    }
    if (h->ncFormat >= 0)
      f.setNcFormat(static_cast<RadxFile::netcdf_format_t>(h->ncFormat));
    /* LROSE bug: Cf2RadxFile writes the receiver bandwidth in MHz to a
     * variable it reads back as Hz, so each save would divide it by 1e6.
     * (NcfRadxFile converts.) Remove this once the library is fixed;
     * test_edit_metadata_preserved_cf2 fails then. */
    if (h->fileFormat == RIO_WFMT_CF2 && v.getRadarReceiverBandwidthMhz() > 0)
      v.setRadarReceiverBandwidthMhz(v.getRadarReceiverBandwidthMhz() * 1.0e6);
    h->spent = true;
    int rc = f.writeToPath(v, std::string(path));
    if (rc != 0) {
      std::string e = f.getErrStr();
      fprintf(stderr, "rio_vol_write_inplace: %s\n", e.c_str());
      while (!e.empty() && (e.back() == '\n' || e.back() == ' '))
        e.pop_back();
      if (err && errcap > 0) copy_str(err, (size_t) errcap, e);
      return -1;
    }
    return 0;
  } catch (...) {
    if (err && errcap > 0) copy_str(err, (size_t) errcap, "exception");
    return -1;
  }
}

} /* extern "C" */

