/* radx_fixture_maker.cc -- see radx_fixture_maker.h. */

#include <Radx/RadxFile.hh>
#include <Radx/RadxVol.hh>
#include <Radx/RadxSweep.hh>
#include <Radx/RadxRay.hh>
#include <Radx/RadxField.hh>
#include <Radx/RadxGeoref.hh>

#include <cstdio>
#include <functional>
#include <string>

#include "radx_fixture_maker.h"

namespace {

int rfm_transform(const char *src, const char *dst, int fmt,
              const std::function<bool(RadxVol &)> &op)
{
  if (!src || !dst) return -1;
  try {
    RadxFile in;
    RadxVol vol;
    if (in.readFromPath(src, vol) != 0) {
      fprintf(stderr, "rfm: read %s: %s\n", src, in.getErrStr().c_str());
      return -1;
    }
    vol.loadSweepInfoFromRays();
    if (!op(vol)) return -1;
    RadxFile out;
    out.setFileFormat(fmt == RFM_CF2 ? RadxFile::FILE_FORMAT_CFRADIAL2
                      : fmt == RFM_DORADE ? RadxFile::FILE_FORMAT_DORADE
                                          : RadxFile::FILE_FORMAT_CFRADIAL);
    if (out.writeToPath(vol, dst) != 0) {
      fprintf(stderr, "rfm: write %s: %s\n", dst, out.getErrStr().c_str());
      return -1;
    }
    return 0;
  } catch (...) {
    return -1;
  }
}

} // namespace

extern "C" {

int rfm_copy(const char *src, const char *dst, int fmt)
{
  return rfm_transform(src, dst, fmt, [](RadxVol &) { return true; });
}

int rfm_shorten_ray0(const char *src, const char *dst, int fmt, int ngates)
{
  return rfm_transform(src, dst, fmt, [ngates](RadxVol &v) {
    if (v.getRays().empty() || ngates < 1) return false;
    RadxRay *r = v.getRays()[0];
    if ((size_t)ngates >= r->getNGates()) return false;
    r->setNGates((size_t)ngates);
    v.setPackingFromRays();
    return true;
  });
}

int rfm_field_to_si08(const char *src, const char *dst, int fmt,
                      const char *field, double scale, double offset)
{
  const std::string name(field);
  return rfm_transform(src, dst, fmt, [&](RadxVol &v) {
    int n = 0;
    for (RadxRay *r : v.getRays()) {
      RadxField *f = r->getField(name);
      if (!f) continue;
      f->convertToSi08(scale, offset);
      n++;
    }
    return n > 0;
  });
}

int rfm_rename_field(const char *src, const char *dst, int fmt,
                     const char *from, const char *to)
{
  const std::string a(from), b(to);
  return rfm_transform(src, dst, fmt, [&](RadxVol &v) {
    int n = 0;
    for (RadxRay *r : v.getRays()) {
      RadxField *f = r->getField(a);
      if (!f) continue;
      f->setName(b);
      n++;
    }
    /* the ray's field-name map is keyed on the old name */
    for (RadxRay *r : v.getRays()) r->loadFieldNameMap();
    return n > 0;
  });
}

int rfm_drop_field_in_sweep(const char *src, const char *dst, int fmt,
                            const char *field, int sweep)
{
  const std::string name(field);
  return rfm_transform(src, dst, fmt, [&](RadxVol &v) {
    const std::vector<RadxSweep *> &sw = v.getSweeps();
    if (sweep < 0 || sweep >= (int)sw.size()) return false;
    int n = 0;
    for (size_t i = sw[sweep]->getStartRayIndex();
         i <= sw[sweep]->getEndRayIndex(); i++) {
      if (v.getRays()[i]->removeField(name) == 0) n++;
    }
    return n > 0;
  });
}

int rfm_giv_tail(const char *src, const char *dst, int fmt,
                 const char *instrument)
{
  const std::string name(instrument);
  return rfm_transform(src, dst, fmt, [&](RadxVol &v) {
    v.setInstrumentName(name);
    v.clearCfactors();
    for (RadxRay *r : v.getRays()) {
      RadxGeoref *g = r->getGeoreference();
      if (!g) return false;
      r->clearCfactors();
      r->setAzimuthDeg(g->getRotation());
      r->setElevationDeg(g->getTilt());
    }
    return true;
  });
}

int rfm_sweep_has_field(const char *path, int sweep, const char *field)
{
  try {
    RadxFile in;
    RadxVol v;
    if (in.readFromPath(path, v) != 0) return -1;
    v.loadSweepInfoFromRays();
    const std::vector<RadxSweep *> &sw = v.getSweeps();
    if (sweep < 0 || sweep >= (int)sw.size()) return -1;
    int with = 0, without = 0;
    for (size_t i = sw[sweep]->getStartRayIndex();
         i <= sw[sweep]->getEndRayIndex(); i++) {
      if (v.getRays()[i]->getField(field)) with++; else without++;
    }
    return without == 0 ? 1 : (with == 0 ? 0 : 2);
  } catch (...) {
    return -1;
  }
}

} /* extern "C" */
