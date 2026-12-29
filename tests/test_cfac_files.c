/* test_cfac_files.c
 *
 * Issue #29: correction-factor (cfac) files on airborne tail-radar sweeps.
 *
 * With CFAC_FILES / DEFAULT_CFAC_FILES naming a file for the radar, soloiv
 * must
 *   - start and show the sweep,
 *   - work out the beam's azimuth and elevation, and the gate ranges, from
 *     the file's own angles plus the corrections,
 *   - on an edit, store the corrections in the file's metadata and leave the
 *     original angles (azimuth, elevation, rotation, tilt, heading, ...) as
 *     they were -- so nothing is corrected twice, and new corrections can
 *     simply replace the old ones,
 *   - use the corrections stored in a file when the list does not name its
 *     radar.
 *
 * Usage: test_cfac_files <cf1|cf2|dorade|legacy>
 *        test_cfac_files /path/to/sweep RADAR-NAME   (a real tail sweep with
 *                                                     a VEL field, by hand)
 *   legacy: the native DORADE reader/writer (needs SOLOIV_DORADE_LEGACY=1).
 * cwd = tests/fixtures; main() stages a private copy and chdirs into it.
 */

#include <math.h>
#include "test_edit_gui.h"
#include "test_edit_nc.h"
#include "radx_fixture_maker.h"

#define EDITED "VEL"
#define SRC_CF1 "airborne/cf1/" \
    "cfrad.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"

static char *g_tmpdir, *g_cfdir, *g_orig, *g_list1, *g_list2;
static int g_legacy;

/* The G-IV format: factors that are zero are left out. */
static const RioCfac C1 = { .range = -120.0, .pitch = 0.42, .drift = -0.53,
                            .rotation = 0.15, .tilt = -1.22 };
/* "Re-derived" corrections; some of C1's are now zero. */
static const RioCfac C2 = { .range = 75.0, .pitch = -0.8, .heading = 0.6,
                            .roll = -0.35, .tilt = 0.98 };

typedef struct { int n; RioRay *r; RioCfac c; int have_c; } Raw;

/* What the file itself holds. */
static Raw *raw_read(void)
{
    gchar *p = g_build_filename(g_tmpdir, g_orig, NULL);
    RioVolH v = rio_vol_open(p);
    Raw *w = g_new0(Raw, 1);
    int i;
    g_assert_nonnull(v);
    w->n = rio_vol_nrays(v);
    w->r = g_new0(RioRay, w->n);
    for (i = 0; i < w->n; i++)
        g_assert_cmpint(rio_vol_ray(v, i, &w->r[i]), ==, 0);
    w->have_c = rio_vol_cfac(v, 0, &w->c);
    rio_vol_close(v);
    g_free(p);
    return w;
}

static void raw_free(Raw *w) { g_free(w->r); g_free(w); }

static double angdist(double a, double b)
{
    return fabs(remainder(a - b, 360.0));
}

/* Earth-relative beam direction from the rotation matrix of the CfRadial
 * document (axis_y_prime): not the formulas soloiv uses. */
static void beam(const RioRay *r, const RioCfac *c, double *az, double *el)
{
    const double k = G_PI / 180.0;
    double R = (r->roll + c->roll) * k, P = (r->pitch + c->pitch) * k;
    double H = (r->heading + c->heading) * k;
    double t = (r->tilt + c->tilt) * k, q = (r->rotation + c->rotation) * k;
    double xa = sin(q) * cos(t), ya = sin(t), za = cos(q) * cos(t);
    double x = (cos(H)*cos(R) + sin(H)*sin(P)*sin(R)) * xa
        + sin(H)*cos(P) * ya + (cos(H)*sin(R) - sin(H)*sin(P)*cos(R)) * za;
    double y = (-sin(H)*cos(R) + cos(H)*sin(P)*sin(R)) * xa
        + cos(H)*cos(P) * ya + (-sin(H)*sin(R) - cos(H)*sin(P)*cos(R)) * za;
    double z = -cos(P)*sin(R) * xa + sin(P) * ya + cos(P)*cos(R) * za;
    *az = atan2(x, y) / k;
    *el = asin(z) / k;
}

static void check_cfac(const char *when, const struct correction_d *g,
                       const RioCfac *w)
{
    const float *gv = &g->azimuth_corr;
    const double *wv = &w->azimuth;
    int i;
    for (i = 0; i < 16; i++)
        TEG_CHECK(fabs(gv[i] - wv[i]) < 1e-4,
                  "%s: correction %d in use is %g, expected %g", when, i,
                  gv[i], wv[i]);
}

static void check_ranges(const char *when, struct dd_general_info *dgi,
                         const RioRay *r, const RioCfac *c)
{
    int i, bad = 0, nc = dgi->dds->celv->number_cells;
    for (i = 0; i < nc; i++) {
        double raw = (r->start_range_km + i * r->gate_spacing_km) * 1000.0;
        if (fabs(dgi->dds->celv->dist_cells[i] - raw) > 0.05 ||
            fabs(dgi->dds->celvc->dist_cells[i] - raw - c->range) > 0.05)
            bad++;
    }
    TEG_CHECK(!bad, "%s: %d of %d gate ranges wrong; gate 0 corrected to %g m,"
              " expected %g", when, bad, nc, dgi->dds->celvc->dist_cells[0],
              r->start_range_km * 1000.0 + c->range);
    i = dd_cell_num(dgi->dds, 0, dgi->dds->celvc->dist_cells[nc / 2]);
    TEG_CHECK(i == nc / 2, "%s: range lookup finds gate %d, not %d", when, i,
              nc / 2);
}

/* Read the sweep the way the display does and compare every ray. */
static void check_sweep(const char *when, const Raw *raw, const RioCfac *c)
{
    struct dd_general_info *dgi = dd_window_dgi(TEG_SCRATCH_WIN);
    double worst = 0, wrot = 0;
    int i, n;

    rio_invalidate_read(dgi);
    g_snprintf(dgi->directory_name, sizeof(dgi->directory_name), "%s/",
               g_tmpdir);
    g_strlcpy(dgi->sweep_file_name, g_orig, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = 0;
    n = dd_absorb_header_info(dgi);
    TEG_CHECK(n == raw->n, "%s: %d rays, expected %d", when, n, raw->n);
    if (n != raw->n) return;
    TEG_CHECK(dgi->dds->radd->scan_mode == AIR,
              "%s: scan mode is %d, not AIR", when, dgi->dds->radd->scan_mode);
    check_ranges(when, dgi, &raw->r[0], c);
    for (i = 0; i < n; i++) {
        double az, el, d;
        if (dd_absorb_ray_info(dgi) < 1) break;
        if (i == 0) check_cfac(when, dgi->dds->cfac, c);
        beam(&raw->r[i], c, &az, &el);
        d = angdist(dd_azimuth_angle(dgi), az) * cos(el * G_PI / 180.0);
        worst = MAX(worst, d);
        worst = MAX(worst, fabs(dd_elevation_angle(dgi) - el));
        wrot = MAX(wrot, angdist(dd_rotation_angle(dgi), raw->r[i].rotation +
                                 c->rotation + raw->r[i].roll + c->roll));
        /* the values read are the file's own; corrections are kept apart */
        TEG_CHECK(fabs(dgi->dds->ryib->azimuth - raw->r[i].az_deg) < 1e-3 &&
                  fabs(dgi->dds->ryib->elevation - raw->r[i].el_deg) < 1e-3 &&
                  fabs(dgi->dds->asib->pitch - raw->r[i].pitch) < 1e-3,
                  "%s: ray %d raw angles altered in memory", when, i);
    }
    TEG_CHECK(i == n, "%s: only %d of %d rays read", when, i, n);
    TEG_CHECK(worst < 0.01, "%s: beam off by up to %g deg", when, worst);
    TEG_CHECK(wrot < 0.01, "%s: rotation off by up to %g deg", when, wrot);
    rio_invalidate_read(dgi);
}

/* The file on disk: original angles, and corrections `c`. */
static void check_file(const char *when, const Raw *was, const RioCfac *c)
{
    Raw *now = raw_read();
    const double *a = &now->c.azimuth, *b = &c->azimuth;
    int i;
    TEG_CHECK(now->have_c == 1, "%s: no corrections in the file", when);
    for (i = 0; i < 16; i++)
        TEG_CHECK(fabs(a[i] - b[i]) < 1e-4,
                  "%s: correction %d in the file is %g, expected %g", when, i,
                  a[i], b[i]);
    TEG_CHECK(now->n == was->n, "%s: ray count changed", when);
    for (i = 0; i < was->n && i < now->n; i++) {
        const RioRay *p = &was->r[i], *q = &now->r[i];
#define SAME(m) TEG_CHECK((float) p->m == (float) q->m, \
            "%s: ray %d " #m " changed from %.7g to %.7g", when, i, p->m, q->m)
        SAME(az_deg); SAME(el_deg); SAME(rotation); SAME(tilt);
        SAME(heading); SAME(roll); SAME(pitch); SAME(drift);
        SAME(start_range_km); SAME(gate_spacing_km);
        SAME(ew_velocity); SAME(ns_velocity);
#undef SAME
        if (teg_failures > 20) break;
    }
    raw_free(now);
}

/* Every gate a ray has holds the edit (a CfRadial-1 file can hold rays of
 * different lengths; past its own end a ray has nothing to edit). */
static void check_edited(const char *when, const Raw *raw, float want)
{
    TegSweep *t = teg_read_field(g_tmpdir, g_orig, EDITED, 0);
    long wrong = 0;
    int i, k;
    TEG_CHECK(t != NULL && t->nrays == raw->n, "%s: file unreadable", when);
    if (!t || t->nrays != raw->n) return;
    for (i = 0; i < t->nrays; i++)
        for (k = 0; k < MIN(t->ncells, raw->r[i].n_gates); k++)
            wrong += !(fabsf(t->v[(long) i * t->ncells + k] - want) < 0.5f);
    TEG_CHECK(!wrong, "%s: %ld gates do not hold the edit", when, wrong);
    teg_sweep_free(t);
}

static void cfac_action(GtkWidget *w, gpointer data)
{
    Raw *raw = raw_read();
    struct dd_general_info *f0 = dd_window_dgi(0);
    (void) w;
    (void) data;
    test_app_runner_pump(20);

    /* CFAC_FILES has been set since before startup, as in the report */
    check_cfac("frame 0 at startup", f0->dds->cfac, &C1);
    check_ranges("frame 0 at startup", f0, &raw->r[0], &C1);
    if (!g_legacy) check_sweep("CFAC_FILES", raw, &C1);

    teg_do_it(0, "assign-value of 63.0 in " EDITED "\n");
    check_edited("first edit", raw, 63.0f);
    check_file("first edit", raw, &C1);

    /* a list that does not name this radar: the stored corrections count,
     * once, and an edit keeps them */
    g_setenv("DEFAULT_CFAC_FILES", "NOTHIS1 > /no/such/file", TRUE);
    if (!g_legacy) check_sweep("stored corrections", raw, &C1);
    teg_do_it(0, "assign-value of 40.0 in " EDITED "\n");
    check_edited("edit with stored corrections", raw, 40.0f);
    check_file("edit with stored corrections", raw, &C1);

    /* re-derived corrections replace the stored ones */
    g_setenv("DEFAULT_CFAC_FILES", g_list2, TRUE);
    if (!g_legacy) check_sweep("re-derived", raw, &C2);
    teg_do_it(0, "assign-value of 63.0 in " EDITED "\n");
    check_edited("edit with re-derived corrections", raw, 63.0f);
    check_file("edit with re-derived corrections", raw, &C2);

    raw_free(raw);
    test_app_runner_pump(10);
}

static char *write_cfac(const char *name, const char *text)
{
    char *p = g_build_filename(g_cfdir, name, NULL);
    g_assert_true(g_file_set_contents(p, text, -1, NULL));
    return p;
}

int main(int argc, char *argv[])
{
    const char *fmt, *radar;
    char *f1, *f2, *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    fmt = argc > 1 ? argv[1] : "cf1";
    g_legacy = !strcmp(fmt, "legacy");

    if (g_legacy) {              /* the native parser needs a native file */
        g_tmpdir = teg_stage_copy("airborne/dorade");
        g_orig = teg_first_file(g_tmpdir, "swp.");
        radar = "N42RF-TM";
    } else if (argc > 2) {
        gchar *dst, *buf = NULL;
        gsize len = 0;
        radar = argv[2];
        g_tmpdir = g_dir_make_tmp("soloiv_i29_XXXXXX", NULL);
        g_orig = g_path_get_basename(fmt);
        dst = g_build_filename(g_tmpdir, g_orig, NULL);
        g_assert_true(g_file_get_contents(fmt, &buf, &len, NULL));
        g_assert_true(g_file_set_contents(dst, buf, len, NULL));
        g_free(buf);
        g_free(dst);
        fmt = "file";
    } else {
        gchar *src = g_build_filename(teg_fixture_root(), SRC_CF1, NULL), *dst;
        int f = !strcmp(fmt, "cf2") ? RFM_CF2 :
            !strcmp(fmt, "dorade") ? RFM_DORADE : RFM_CF1;
        radar = "noaa1-master";
        g_tmpdir = g_dir_make_tmp("soloiv_i29_XXXXXX", NULL);
        g_orig = g_strdup_printf(
            f == RFM_DORADE ? "swp.1220907125318.%.8s.857.20.0_AIR_v1" :
            f == RFM_CF2 ? "cfrad2.20220907_125318.857_to_20220907_125322.837_%s_AIR.nc" :
            "cfrad.20220907_125318.857_to_20220907_125322.837_%s_AIR.nc", radar);
        dst = g_build_filename(g_tmpdir, g_orig, NULL);
        g_assert_cmpint(rfm_giv_tail(src, dst, f, radar), ==, 0);
        g_free(src);
        g_free(dst);
    }
    g_assert_nonnull(g_orig);

    g_cfdir = g_dir_make_tmp("soloiv_i29cfac_XXXXXX", NULL);
    f1 = write_cfac("cfac1", "range_delay_corr = -120.0\n"
        "pitch_corr       =    0.42\ndrift_corr       =   -0.53\n"
        "rot_angle_corr   =    0.15\ntilt_corr        =   -1.22\n");
    f2 = write_cfac("cfac2", "range_delay_corr = 75\npitch_corr = -0.8\n"
        "heading_corr = 0.6\nroll_corr = -0.35\ntilt_corr = 0.98\n");
    g_list1 = g_strdup_printf("OTHER-X > /no/such/file %s > %s", radar, f1);
    g_list2 = g_strdup_printf("%s > %s", radar, f2);
    g_unsetenv("DEFAULT_CFAC_FILES");
    g_unsetenv("DEFAULT_CFAC_FILE");
    g_unsetenv("CFAC_FILE");
    g_setenv("CFAC_FILES", g_list1, TRUE);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.cfac.%s", fmt);
    rc = test_app_runner_run(appid, cfac_action, NULL);
    g_free(appid);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    teg_rm_tree(g_cfdir);
    g_free(f1);
    g_free(f2);
    return rc ? rc : (teg_failures != 0);
}
