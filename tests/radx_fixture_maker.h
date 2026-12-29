/* radx_fixture_maker.h
 *
 * Build synthetic sweep files for the write-path tests, with libRadx
 * directly (C++, radx_fixture_maker.cc): each call reads `src`, changes the
 * volume in one way, and writes it to the exact path `dst` as CfRadial-1
 * (fmt RFM_CF1), CfRadial-2 (RFM_CF2) or DORADE (RFM_DORADE). Each returns
 * 0 on success.
 */

#ifndef RADX_FIXTURE_MAKER_H
#define RADX_FIXTURE_MAKER_H

#ifdef __cplusplus
extern "C" {
#endif

enum { RFM_CF1 = 1, RFM_CF2 = 2, RFM_DORADE = 3 };

/* Unchanged copy, in the given format. */
int rfm_copy(const char *src, const char *dst, int fmt);

/* Cut ray 0 of the volume to `ngates` gates (the other rays keep theirs). */
int rfm_shorten_ray0(const char *src, const char *dst, int fmt, int ngates);

/* Re-pack field `field` on every ray as SI08 with the given scale/offset. */
int rfm_field_to_si08(const char *src, const char *dst, int fmt,
                      const char *field, double scale, double offset);

/* Rename field `from` to `to` on every ray. */
int rfm_rename_field(const char *src, const char *dst, int fmt,
                     const char *from, const char *to);

/* Remove field `field` from every ray of sweep index `sweep`. */
int rfm_drop_field_in_sweep(const char *src, const char *dst, int fmt,
                            const char *field, int sweep);

/* Turn an airborne tail sweep into one as the G-IV files hold it: named
 * `instrument`, with no correction factors, and azimuth/elevation holding the
 * antenna's own rotation/tilt instead of earth-relative angles. */
int rfm_giv_tail(const char *src, const char *dst, int fmt,
                 const char *instrument);

/* Does every ray of sweep index `sweep` of `path` carry field `field`?
 * 1 all, 0 none, 2 some, -1 error. */
int rfm_sweep_has_field(const char *path, int sweep, const char *field);

#ifdef __cplusplus
}
#endif

#endif /* RADX_FIXTURE_MAKER_H */
