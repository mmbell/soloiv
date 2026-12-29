/* test_cmds_copy_threshold.c
 *
 * Command audit, copy / threshold group: copy, duplicate, flagged-copy,
 * establish-and-reset, shift-field, threshold (and first-good-gate),
 * unconditional-delete, forced-unfolding (and nyquist-velocity),
 * radial-shear, ignore-field, rewrite, rescale-field, for-each-ray.
 *
 * Every row runs the command text on a real ray and compares gates with
 * values worked out by hand in physical units. The fields have different
 * scales, a nonzero bias and, where it matters, different bad flags.
 *
 *   S  scale 100, bias    0      T  scale 50, bias 300, bad flag -32000
 *
 * The first part runs through "OK Do It!" and reads the file back.
 * cwd = tests/fixtures.
 */

#include <fcntl.h>
#include <math.h>
#include "test_edit_gui.h"
#include "edit_cmd_helpers.h"

#define WIN 5
#define BADT (-32000)
#define CF1_FILE "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc"
#define DOR_FILE "swp.1140703215739.KLTX.317.0.9_SUR_v775"

extern GString *gs_complaints;

static struct dd_general_info *dgi;
static int ng;                       /* gates in the ray */
static const char *row;              /* name of the running row */

#define EXPECT(fld, gate, want) \
    (teg_failures += edcmd_expect(dgi, row, fld, gate, want))

static struct parameter_d *parm_of(const char *name)
{
    int fn = dd_find_field(dgi, (char *)name);
    g_assert_cmpint(fn, >=, 0);
    return dgi->dds->parm[fn];
}

static void set_bad_flag(const char *name, int bad)
{
    parm_of(name)->bad_data = bad;
    edcmd_fill(dgi, name, NAN);
}

/* S: gate g holds g - 50 (so both signs), with bad gates 7 and 20 */
static double s_val(int g)
{
    return (g == 7 || g == 20) ? NAN : g - 50.0;
}

static void start(const char *name)
{
    int g;
    row = name;
    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "S", 100.f, 0.f);
    edcmd_make_field(dgi, "T", 50.f, 300.f);
    set_bad_flag("T", BADT);
    for (g = 0; g < ng; g++) edcmd_set(dgi, "S", g, s_val(g));
}

static void run(const char *text)
{
    TEG_CHECK(edcmd_run(EDCMD_FER, text), "%s: \"%s\" did not parse", row, text);
    TEG_CHECK(!return_sed_stuff()->punt, "%s: \"%s\" punted: %s", row, text,
              gs_complaints->str);
}

/* the command must refuse, with a message naming `what` */
static void run_refused(const char *text, const char *what)
{
    edcmd_run(EDCMD_FER, text);
    TEG_CHECK(return_sed_stuff()->punt && strstr(gs_complaints->str, what),
              "%s: \"%s\" should be refused with a message about %s (punt %d,"
              " \"%s\")", row, text, what, return_sed_stuff()->punt,
              gs_complaints->str);
}

/* ---- copy, duplicate, flagged-copy, establish-and-reset ---- */

static void copy_rows(void)
{
    int g;

    start("copy S to T");
    edcmd_fill(dgi, "T", 9.0);
    run("copy S to T");
    for (g = 0; g < ng; g++) EXPECT("T", g, s_val(g));

    start("copy inside a boundary");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set_boundary(5, 30);
    run("copy from S to T");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g >= 5 && g <= 30 ? s_val(g) : 9.0);

    start("copy T to S (bias in the source)");
    edcmd_fill(dgi, "T", -12.5);
    edcmd_set(dgi, "T", 0, NAN);
    edcmd_set(dgi, "T", ng - 1, NAN);
    run("copy T to S");
    for (g = 0; g < ng; g++)
        EXPECT("S", g, g == 0 || g == ng - 1 ? NAN : -12.5);

    start("duplicate ignores the boundary");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set_boundary(5, 30);
    run("duplicate S in T");
    for (g = 0; g < ng; g++) EXPECT("T", g, s_val(g));

    /* the same packing, so only the bad flags differ */
    start("duplicate, same scale, other bad flag");
    edcmd_make_field(dgi, "U", 100.f, 0.f);
    set_bad_flag("U", BADT);
    run("duplicate S in U");
    for (g = 0; g < ng; g++) EXPECT("U", g, s_val(g));
    edcmd_fill(dgi, "U", 9.0);
    run("copy S to U");
    for (g = 0; g < ng; g++) EXPECT("U", g, s_val(g));

    start("copy of a value too big for the destination");
    edcmd_make_field(dgi, "V", 1000.f, 0.f);
    run("copy S to V");
    EXPECT("V", 0, NAN);             /* -50 */
    EXPECT("V", 30, -20.0);
    EXPECT("V", 90, NAN);            /* 40 */

    start("flagged-copy");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set_boundary(3, 60);
    /* the value of a bad gate is not tested, so 7 and 20 are not flagged */
    run("clear-bad-flags\nset-bad-flags when S below 0.\n"
        "flagged-copy S to T");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g >= 3 && g < 50 && !isnan(s_val(g)) ? s_val(g) : 9.0);

    start("flagged-copy of bad gates");
    edcmd_fill(dgi, "T", 9.0);
    run("copy-bad-flags from S\nflagged-copy S to T");
    for (g = 0; g < ng; g++) EXPECT("T", g, isnan(s_val(g)) ? NAN : 9.0);

    start("establish-and-reset");
    edcmd_fill(dgi, "T", 9.0);
    run("establish-and-reset S to T\nestablish-and-reset S to ERNEW");
    for (g = 0; g < ng; g++) {
        EXPECT("T", g, NAN);
        EXPECT("ERNEW", g, NAN);
        EXPECT("S", g, s_val(g));
    }

    start("missing source field");
    run_refused("copy NOPE to T", "NOPE");
    start("missing source field");
    run_refused("duplicate NOPE in T", "NOPE");
}

/* ---- shift-field ---- */

static void shift_one(const char *name, const char *dst, int shift)
{
    gchar *t = g_strdup_printf("gates-shifted is %d", shift);
    gchar *f = g_strdup_printf("shift-field S put-in %s", dst);
    int g;

    start(name);
    edcmd_run(EDCMD_ONCE, t);
    run(f);
    for (g = 0; g < ng; g++)
        EXPECT(dst, g, g - shift < 0 || g - shift >= ng ? NAN
                       : s_val(g - shift));
    g_free(t);
    g_free(f);
}

static void shift_rows(void)
{
    shift_one("shift by 0", "T", 0);
    shift_one("shift out by 3", "T", 3);
    shift_one("shift in by 3", "T", -3);
    shift_one("shift out by 3 in place", "S", 3);
    shift_one("shift in by 3 in place", "S", -3);
    shift_one("shift out by the whole ray", "T", ng);
    shift_one("shift out past the ray", "T", ng + 9);
    shift_one("shift in past the ray", "T", -ng - 9);
}

/* ---- threshold, unconditional-delete ---- */

static void threshold_rows(void)
{
    int g;

    start("threshold below");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set(dgi, "T", 100, NAN);
    run("threshold T on S below -10.0");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g < 40 || g == 100 ? NAN : 9.0);

    start("threshold above");
    edcmd_fill(dgi, "T", 9.0);
    run("threshold T on S above -10.0");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g > 40 || isnan(s_val(g)) ? NAN : 9.0);

    /* the parser takes "ab" for above */
    start("threshold ab");
    edcmd_fill(dgi, "T", 9.0);
    run("threshold T on S ab -10.0");
    EXPECT("T", 41, NAN);
    EXPECT("T", 40, 9.0);

    start("threshold between");
    edcmd_fill(dgi, "T", 9.0);
    run("threshold T on S between -10.0 and 10.0");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, isnan(s_val(g)) ||
               (s_val(g) >= -10. && s_val(g) <= 10.) ? NAN : 9.0);
    start("threshold between, one value");
    TEG_CHECK(!edcmd_run(EDCMD_FER, "threshold T on S between -10.0"),
              "%s: accepted", row);
    g_free(teg_collect_messages());

    start("threshold on a field with a bias");
    edcmd_fill(dgi, "T", 3.0);
    edcmd_set(dgi, "T", 0, -8.0);
    edcmd_set(dgi, "T", ng - 1, -8.0);
    edcmd_fill(dgi, "S", 1.0);
    run("threshold S on T below -5.0");
    for (g = 0; g < ng; g++)
        EXPECT("S", g, g == 0 || g == ng - 1 ? NAN : 1.0);

    start("threshold a field on itself, in a boundary");
    edcmd_set_boundary(10, 60);
    run("threshold S on S above 0.0");
    for (g = 0; g < ng; g++)
        EXPECT("S", g, g > 50 && g <= 60 ? NAN : s_val(g));

    start("first-good-gate");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_run(EDCMD_ONCE, "first-good-gate is 4");
    run("threshold T on S above 500.");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g < 4 || isnan(s_val(g)) ? NAN : 9.0);

    start("first-good-gate past the ray");
    edcmd_run(EDCMD_ONCE, "first-good-gate is 20000");
    run("threshold S on S above 500.");
    for (g = 0; g < ng; g++) EXPECT("S", g, NAN);

    start("threshold, missing fields");
    run_refused("threshold S on NOPE below 0.0", "NOPE");
    start("threshold, missing fields");
    run_refused("threshold NOPE on S below 0.0", "NOPE");

    start("unconditional-delete");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set_boundary(0, 9);
    run("unconditional-delete in T");
    for (g = 0; g < ng; g++) EXPECT("T", g, g < 10 ? NAN : 9.0);

    start("unconditional-delete, missing field");
    edcmd_set_boundary(0, 9);
    run_refused("unconditional-delete in NOPE", "NOPE");
}

/* ---- forced-unfolding ---- */

static void unfold_one(const char *name, const char *fld, double ctr,
                       double in, double want)
{
    gchar *t = g_strdup_printf("forced-unfolding in %s around %g", fld, ctr);
    start(name);
    edcmd_run(EDCMD_ONCE, "nyquist-velocity is 10");
    edcmd_fill(dgi, fld, in);
    edcmd_set(dgi, fld, 3, NAN);
    edcmd_set_boundary(0, 50);
    run(t);
    EXPECT(fld, 0, want);
    EXPECT(fld, 3, NAN);
    EXPECT(fld, 50, want);
    EXPECT(fld, 51, in);
    EXPECT(fld, ng - 1, in);
    g_free(t);
}

static void unfold_rows(void)
{
    static const char *f[] = { "S", "T" };
    int i;
    for (i = 0; i < 2; i++) {
        unfold_one("unfold 15 around 0", f[i], 0., 15., -5.);
        unfold_one("unfold -15 around 0", f[i], 0., -15., 5.);
        unfold_one("unfold 9 around 0", f[i], 0., 9., 9.);
        unfold_one("unfold -9 around 0", f[i], 0., -9., -9.);
        unfold_one("unfold -8 around 25", f[i], 25., -8., 32.);
        unfold_one("unfold 47 around -5", f[i], -5., 47., -13.);
    }
    start("the sweep's own Nyquist velocity");
    dgi->dds->radd->eff_unamb_vel = 20.f;
    edcmd_fill(dgi, "T", 25.);
    run("forced-unfolding in T around 0.");
    EXPECT("T", 5, -15.);

    start("unfolding, missing field");
    run_refused("forced-unfolding in NOPE around 0.", "NOPE");
}

/* ---- radial-shear: val[i+n] - val[i] ---- */

static double sq(int g) { return g == 30 ? NAN : g * g / 100.0 - 20.0; }

static void shear_one(const char *name, const char *src, const char *dst,
                      int n)
{
    gchar *t = g_strdup_printf("offset-for-radial-shear is %d gates", n);
    gchar *f = g_strdup_printf("radial-shear in %s put-in %s", src, dst);
    int g;

    start(name);
    for (g = 0; g < ng; g++) edcmd_set(dgi, src, g, sq(g));
    edcmd_run(EDCMD_ONCE, t);
    run(f);
    for (g = 0; g < ng; g++) {
        double want = g + n < 0 || g + n >= ng ? NAN : sq(g + n) - sq(g);
        double got = edcmd_get(dgi, dst, g);
        /* two rounded inputs and a rounded result */
        double tol = 2 * edcmd_tol(dgi, src) + edcmd_tol(dgi, dst);
        TEG_CHECK(isnan(want) ? isnan(got) : fabs(got - want) <= tol,
                  "%s: gate %d is %g, expected %g", name, g, got, want);
    }
    g_free(t);
    g_free(f);
}

static void shear_rows(void)
{
    int g;
    shear_one("shear S to T", "S", "T", 2);
    shear_one("shear T to S", "T", "S", 2);
    shear_one("shear T to a new field", "T", "SHNEW", 3);
    shear_one("shear in place", "T", "T", 2);
    shear_one("shear inward", "S", "T", -2);
    shear_one("shear inward in place", "S", "S", -2);
    shear_one("shear offset past the ray", "S", "T", ng + 50);
    shear_one("shear offset before the ray", "S", "T", -ng - 50);

    start("shear in a boundary");
    edcmd_fill(dgi, "T", 9.0);
    edcmd_set_boundary(100, ng - 1);
    edcmd_run(EDCMD_ONCE, "offset-for-radial-shear is 1 gates");
    run("radial-shear in S put-in T");
    for (g = 0; g < ng; g++)
        EXPECT("T", g, g < 100 ? 9.0 : g == ng - 1 ? NAN : 1.0);

    start("shear, missing field");
    run_refused("radial-shear in NOPE put-in T", "NOPE");
}

/* ---- ignore-field, rewrite, rescale-field ---- */

static void misc_rows(void)
{
    int g;

    start("ignore-field");
    run("ignore-field T");
    TEG_CHECK(dd_find_field(dgi, "T") < 0, "ignore-field left T");
    TEG_CHECK(return_sed_stuff()->modified, "ignore-field: ray not modified");
    start("ignore-field, missing field");
    run("ignore-field NOPE");       /* nothing to ignore: no crash */

    start("rewrite");
    run("rewrite");
    TEG_CHECK(return_sed_stuff()->modified, "rewrite: ray not modified");
    for (g = 0; g < ng; g++) EXPECT("S", g, s_val(g));

    start("rescale-field");
    run("rescale-field S 20.0 -300.0");
    TEG_CHECK(parm_of("S")->parameter_scale == 20.f &&
              parm_of("S")->parameter_bias == -300.f,
              "rescale-field: S has scale %g bias %g",
              parm_of("S")->parameter_scale, parm_of("S")->parameter_bias);
    for (g = 0; g < ng; g++) EXPECT("S", g, s_val(g));

    start("rescale-field twice");
    run("rescale-field S 20.0 -300.0\nrescale-field S 100.0 5.0");
    for (g = 0; g < ng; g++) EXPECT("S", g, s_val(g));

    start("rescale-field, no room");
    run_refused("rescale-field S 30000.0 0.0", "fit");
    start("rescale-field, scale 0");
    run_refused("rescale-field S 0.0 0.0", "scale");
    start("rescale-field, missing field");
    run_refused("rescale-field NOPE 10.0 0.0", "NOPE");
}

/* ---- rays 1 and 2, and a second sweep, straight through the reader ---- */

/* Load a sweep and check commands ray by ray. A different boundary on each
 * ray, so that anything left from the ray before shows. */
static void ray_rows(const char *label, const char *dir, const char *file,
                     int sweep, int fmt, int legacy)
{
    static const int b1[3] = { 2, 50, 20 }, b2[3] = { 60, 70, 21 };
    gchar *what = g_strdup_printf("%s, sweep %d", label, sweep);
    int r, g, nrays;

    dgi = dd_window_dgi(WIN);
    dgi->rio_req_sweep = sweep;
    if (legacy) {                /* this reader wants the file open */
        gchar *path = g_strdup_printf("%s%s", dir, file);
        dgi->in_swp_fid = open(path, O_RDONLY);
        g_assert_cmpint(dgi->in_swp_fid, >, 0);
        g_free(path);
    }
    dgi = edcmd_load_sweep(WIN, dir, file, fmt, &nrays);
    if (!legacy) g_assert_cmpint(nrays, >, 3);
    for (r = 0; r < 3; r++) {
        double *dbz;
        float scale;
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        ng = edcmd_ngates(dgi);
        edcmd_reset_seds(WIN);
        row = what;
        dbz = g_new(double, ng);
        for (g = 0; g < ng; g++) dbz[g] = edcmd_get(dgi, "DBZ", g);

        edcmd_set_boundary(MIN(b1[r], ng - 4), MIN(b2[r], ng - 2));
        /* two commands using the new field in turn */
        run("copy DBZ to NEWF\nmultiply NEWF by 2.0 put-in NEWF\n"
            "radial-shear in DBZ put-in SHN");
        for (g = 0; g < ng; g++) {
            int in = g >= MIN(b1[r], ng - 4) && g <= MIN(b2[r], ng - 2);
            EXPECT("NEWF", g, in ? 2 * dbz[g] : NAN);
            EXPECT("SHN", g, in && !isnan(dbz[g]) ? 0.0 : NAN);
        }
        /* the help's own way to rename a field */
        run("duplicate DBZ in DBR\nignore DBZ");
        for (g = 0; g < ng; g++) EXPECT("DBR", g, dbz[g]);
        TEG_CHECK(dd_find_field(dgi, "DBZ") < 0, "%s ray %d: DBZ not ignored",
                  what, r);

        /* and rescaling a field the file has */
        {
            double *v = g_new(double, ng);
            for (g = 0; g < ng; g++) v[g] = edcmd_get(dgi, "VEL", g);
            scale = parm_of("VEL")->parameter_scale;
            run("rescale-field VEL 10.0 40.0");
            for (g = 0; g < ng; g++) EXPECT("VEL", g, v[g]);
            TEG_CHECK(scale != 10.f || r > 0, "%s: test needs a rescale", what);
            g_free(v);
        }
        g_free(dbz);
        if (teg_failures > 40) break;
    }
    g_free(what);
}

/* ---- on disk ---- */

static char *g_dir_disk, *g_file_disk;

static long disk_compare(const TegSweep *a, const TegSweep *b, double add,
                         int only_above, double tol)
{
    long n = 0, i, tot = (long)a->nrays * a->ncells;
    for (i = 0; i < tot; i++) {
        int bad = a->v[i] == a->bad || (only_above && a->v[i] <= 10.f);
        if (bad ? b->v[i] != b->bad
            : b->v[i] == b->bad || fabs(b->v[i] - a->v[i] - add) > tol)
            n++;
    }
    return n;
}

static void edit(int frame, const char *text)
{
    gchar *m = teg_do_it_msgs(frame, text);
    TEG_CHECK(!*m, "message after \"%s\": %s", text, m);
    g_free(m);
}

static void disk_rows(void)
{
    TegSweep *dbz = teg_read_field(g_dir_disk, g_file_disk, "DBZ", 0);
    TegSweep *vel = teg_read_field(g_dir_disk, g_file_disk, "VEL", 0);
    TegSweep *n, *v;
    long k;

    /* no boundary: the flags leave gates of the new field unwritten */
    edit(0, "clear-bad-flags\nset-bad-flags when DBZ above 10.0\n"
                 "flagged-copy DBZ to NEWF\nrescale-field VEL 10.0 40.0\n");
    n = teg_read_field(g_dir_disk, g_file_disk, "NEWF", 0);
    v = teg_read_field(g_dir_disk, g_file_disk, "VEL", 0);
    TEG_CHECK(n != NULL, "NEWF is not in the file");
    if (n) {
        k = disk_compare(dbz, n, 0.0, 1, 0.01);
        TEG_CHECK(k == 0, "on disk: %ld gates of NEWF are wrong", k);
    }
    TEG_CHECK(v != NULL, "VEL is not in the file");
    if (v) {
        k = disk_compare(vel, v, 0.0, 0, 0.051);
        TEG_CHECK(k == 0, "on disk: %ld gates of the rescaled VEL are wrong",
                  k);
    }
    teg_sweep_free(n);
    teg_sweep_free(v);

    /* renaming a field, on every ray */
    edit(0, "duplicate DBZ in DBR\nignore-field DBZ\n");
    n = teg_read_field(g_dir_disk, g_file_disk, "DBR", 0);
    v = teg_read_field(g_dir_disk, g_file_disk, "DBZ", 0);
    TEG_CHECK(n && !v, "rename: DBR %s the file, DBZ %s", n ? "in" : "not in",
              v ? "still there" : "gone");
    if (n) {
        k = disk_compare(dbz, n, 0.0, 0, 0.01);
        TEG_CHECK(k == 0, "on disk: %ld gates of DBR are wrong", k);
    }
    teg_sweep_free(n);
    teg_sweep_free(v);
    teg_sweep_free(dbz);
    teg_sweep_free(vel);
}

static void action(GtkWidget *w, gpointer user_data)
{
    gchar *root = g_strdup_printf("%s/", teg_fixture_root());
    gchar *d;
    int nrays;

    (void)w;
    (void)user_data;
    test_app_runner_pump(20);
    disk_rows();        /* first: the ray rows redirect the editor's frame */

    d = g_strdup_printf("%sground/cf1/", root);
    dgi = edcmd_load_sweep(WIN, d, CF1_FILE, CFRADIAL_FMT, &nrays);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    ng = edcmd_ngates(dgi);
    g_assert_cmpint(ng, ==, 112);
    copy_rows();
    shift_rows();
    threshold_rows();
    unfold_rows();
    shear_rows();
    misc_rows();

    ray_rows("CfRadial", d, CF1_FILE, 0, CFRADIAL_FMT, 0);
    g_free(d);
    d = g_strdup_printf("%sground/dorade/", root);
    ray_rows("DORADE", d, DOR_FILE, 0, CFRADIAL_FMT, 0);
    ray_rows("legacy DORADE", d, DOR_FILE, 0, DORADE_FMT, 1);
    g_free(d);
    g_free(root);

    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    int rc;

    g_test_init(&argc, &argv, NULL);
    g_dir_disk = teg_stage_copy("ground/cf1");
    g_file_disk = teg_first_file(g_dir_disk, NULL);
    /* the fixture root may be relative to the start directory */
    teg_enter(g_dir_disk);
    rc = test_app_runner_run("org.lrose.soloiv.test.cmdscopythr", action, NULL);
    teg_enter("/");
    teg_rm_tree(g_dir_disk);
    g_printerr("%d failing checks\n", teg_failures);
    return rc ? rc : (teg_failures != 0);
}
