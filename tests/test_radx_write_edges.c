/* test_radx_write_edges.c
 *
 * Edge cases of the Radx read-modify-write path (rio_write_ray ->
 * rio_vol_put_ray_field_si16 -> rio_write_sweep_end): the editor writes each
 * edited ray back into the volume it was read from, and that volume is
 * written over the original file. Each case builds a synthetic file with
 * libRadx (radx_fixture_maker.cc) in a private temp dir, runs an edit pass
 * through a dgi the way dd_edd does, and checks the file with the shim
 * reader (rio_vol_open), which sees every gate of every ray.
 *
 *   gates    A ray with more gates than the dgi's number_cells (the sweep
 *            has more than MAXCVGATES gates): gates past number_cells must
 *            be left alone, not erased.
 *   ragged   Rays of different lengths (CfRadial-1 n_points files): the dgi
 *            holds the longest ray, not just as many gates as ray 0; gates
 *            past a ray's own end are bad; an edit that puts data there is
 *            saved, and the rays it does not lengthen keep their length.
 *   ragged_cf2  The same edit on a CfRadial-2 file.
 *   si08     An edited value outside the field's native packing (an SI08
 *            field, +-63.5 at scale 0.5) must survive the write, not
 *            become missing; the rest of the field stays as it was, and
 *            the writer posts a notice naming the field.
 *   absent   A ray that lacks a source field (a CfRadial-2 sweep group
 *            without it) must not gain an all-missing copy of it when
 *            another field is edited.
 *   longname A field whose name is 128+ characters is written back under
 *            its full name, not duplicated under a truncated one.
 *   failray  A ray that could not be put back must stop the save: the file
 *            stays as it was and the reason is reported.
 *
 * Usage: test_radx_write_edges <case>.  cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "radar_io.h"
#include "radx_fixture_maker.h"
#include "test_app_runner.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define WIN 4
#define GROUND_CF1 "ground/cf1/cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc"
#define VOLUME_CF1 "volume/cfrad.20240903_120049.313_to_20240903_120613.852_SEAPOL_SUR.nc"

static const char *g_case = "gates";
static char *g_tmp;

static gchar *fixture(const char *rel)
{
    const char *e = g_getenv("SOLOIV_FIXTURE_DIR");
    return g_build_filename((e && *e) ? e : SOLOIV_FIXTURE_DIR, rel, NULL);
}

/* Index of field `name` in an open shim volume, or -1. */
static int shim_field(RioVolH vh, const char *name)
{
    int f, n = rio_vol_nfields(vh);
    for (f = 0; f < n; f++)
        if (!g_strcmp0(rio_vol_field_name(vh, f), name)) return f;
    return -1;
}

/* Every gate of field `name` on volume ray `ray` of `path` (g_free), with
 * missing gates as NAN. NULL if the ray lacks the field. */
static float *shim_ray(const char *path, const char *name, int ray, int *ng)
{
    RioVolH vh = rio_vol_open(path);
    const float *d;
    float miss, *out = NULL;
    int f, i;
    g_assert_nonnull(vh);
    f = shim_field(vh, name);
    if (f >= 0 && rio_vol_ray_field_fl32(vh, ray, f, &d, ng, &miss) == 0) {
        out = g_new(float, *ng);
        for (i = 0; i < *ng; i++) out[i] = d[i] == miss ? NAN : d[i];
    }
    rio_vol_close(vh);
    return out;
}

/* Load sweep `sweep` of dir/file into the dgi of window WIN. */
static struct dd_general_info *load(const char *file, int sweep, int *nrays)
{
    struct dd_general_info *dgi = dd_window_dgi(WIN);
    gchar *dslash = g_strdup_printf("%s/", g_tmp);
    rio_invalidate_read(dgi);
    g_strlcpy(dgi->directory_name, dslash, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = sweep;
    g_free(dslash);
    *nrays = dd_absorb_header_info(dgi);
    g_assert_cmpint(*nrays, >, 0);
    return dgi;
}

/* An edit pass over the loaded sweep: gate g of field slot fn gets phys[k]
 * (as the editor's scaled int16) for each k < n, on every ray. */
static void edit_pass(struct dd_general_info *dgi, int nrays, int fn,
                      const int *gates, const float *phys, int n)
{
    struct parameter_d *p = dgi->dds->parm[fn];
    int r, k;
    for (r = 0; r < nrays; r++) {
        short *q;
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        q = (short *)dgi->dds->qdat_ptrs[fn];
        for (k = 0; k < n; k++)
            q[gates[k]] = (short)lrint(phys[k] * p->parameter_scale +
                                       p->parameter_bias);
        g_assert_cmpint(rio_write_ray(dgi), ==, 1);
    }
    g_assert_cmpint(rio_write_sweep_end(dgi), ==, 0);
}

static gboolean same_val(float a, float b)
{
    return (isnan(a) && isnan(b)) || a == b;
}

/* ---- gates: data past number_cells survives an edit ---------------- */
static void case_gates(void)
{
    const char *file = "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc";
    gchar *src = fixture(GROUND_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    struct dd_general_info *dgi;
    float *before, *after, val = 12.34f;
    int nrays, nb, na, fn, g0 = 0, i, lost = 0;

    g_assert_cmpint(rfm_copy(src, dst, RFM_CF1), ==, 0);
    before = shim_ray(dst, "DBZ", 1, &nb);
    g_assert_nonnull(before);
    g_assert_cmpint(nb, >, 40);

    dgi = load(file, 0, &nrays);
    dgi->dds->celv->number_cells = 40;          /* as if clipped there */
    fn = dd_find_field(dgi, "DBZ");
    g_assert_cmpint(fn, >=, 0);
    edit_pass(dgi, nrays, fn, &g0, &val, 1);
    g_assert_cmpstr(rio_last_write_notice(), ==, "");
    rio_invalidate_read(dgi);

    after = shim_ray(dst, "DBZ", 1, &na);
    g_assert_nonnull(after);
    g_assert_cmpint(na, ==, nb);
    g_assert_cmpfloat(fabsf(after[0] - val), <, 0.006);   /* the edit */
    for (i = 1; i < nb; i++)
        if (!same_val(before[i], after[i])) {
            if (!lost)
                g_printerr("gate %d: %g -> %g\n", i, before[i], after[i]);
            lost++;
        }
    if (lost)
        g_error("%d gates of ray 1 changed by an edit of gate 0 only "
                "(number_cells %d, ray has %d gates)", lost, 40, nb);
    g_free(before);
    g_free(after);
    g_free(src);
    g_free(dst);
}

/* ---- ragged: rays of different lengths ----------------------------- */
static void case_ragged(int fmt)
{
    const char *file = fmt == RFM_CF2 ?
        "cfrad2.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc" :
        "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc";
    gchar *src = fixture(GROUND_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    struct dd_general_info *dgi;
    struct parameter_d *p;
    float *b0, *b1, *a, val = 12.34f;
    int nrays, n0, n1, na, fn, r, i, far;
    short *q;

    g_assert_cmpint(rfm_shorten_ray0(src, dst, fmt, 40), ==, 0);
    b0 = shim_ray(dst, "DBZ", 0, &n0);
    b1 = shim_ray(dst, "DBZ", 1, &n1);
    g_assert_nonnull(b0);
    g_assert_nonnull(b1);
    g_assert_cmpint(n1, >, 60);
    if (fmt == RFM_CF1) g_assert_cmpint(n0, ==, 40);
    far = n1 - 5;

    /* reading: the sweep is as long as its longest ray */
    dgi = load(file, 0, &nrays);
    g_assert_cmpint(dgi->dds->celv->number_cells, ==, n1);
    g_assert_cmpint(dgi->dds->celvc->number_cells, ==, n1);
    g_assert_cmpfloat(dgi->dds->celvc->dist_cells[n1 - 1], >,
                      dgi->dds->celvc->dist_cells[n1 - 2]);
    fn = dd_find_field(dgi, "DBZ");
    g_assert_cmpint(fn, >=, 0);
    p = dgi->dds->parm[fn];
    for (r = 0; r < nrays; r++) {
        const float *b = r == 0 ? b0 : b1;
        int n = r == 0 ? n0 : n1;
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        q = (short *)dgi->dds->qdat_ptrs[fn];
        for (i = 0; r < 2 && i < n1; i++) {
            if (i >= n || isnan(b[i]))
                g_assert_cmpint(q[i], ==, (short)p->bad_data);
            else
                g_assert_cmpfloat(fabs((q[i] - p->parameter_bias) /
                                       p->parameter_scale - b[i]), <, 0.02);
        }
        /* editing: one gate past the short ray's end; a gate of ray 1 */
        if (r == 0) q[45] = (short)lrint(val * p->parameter_scale +
                                         p->parameter_bias);
        if (r == 1) q[far] = (short)lrint(val * p->parameter_scale +
                                          p->parameter_bias);
        g_assert_cmpint(rio_write_ray(dgi), ==, 1);
    }
    g_assert_cmpint(rio_write_sweep_end(dgi), ==, 0);
    rio_invalidate_read(dgi);

    a = shim_ray(dst, "DBZ", 0, &na);
    g_assert_nonnull(a);
    g_assert_cmpint(na, ==, fmt == RFM_CF1 ? 46 : n1);
    g_assert_cmpfloat(fabsf(a[45] - val), <, 0.006);
    for (i = 0; i < 40; i++) g_assert_true(same_val(a[i], b0[i]));
    for (i = 40; i < na; i++) g_assert_true(i == 45 || isnan(a[i]));
    g_free(a);
    /* the other fields of the lengthened ray are only padded */
    a = shim_ray(dst, "VEL", 0, &na);
    g_assert_nonnull(a);
    for (i = 40; i < na; i++) g_assert_true(isnan(a[i]));
    g_free(a);
    a = shim_ray(dst, "DBZ", 1, &na);
    g_assert_nonnull(a);
    g_assert_cmpint(na, ==, n1);
    for (i = 0; i < n1; i++)
        g_assert_true(i == far ? fabsf(a[i] - val) < 0.006f
                               : same_val(a[i], b1[i]));
    g_free(a);

    /* an edit that adds nothing past the end leaves the length alone */
    g_assert_cmpint(rfm_shorten_ray0(src, dst, fmt, 40), ==, 0);
    dgi = load(file, 0, &nrays);
    i = 0;
    edit_pass(dgi, nrays, dd_find_field(dgi, "DBZ"), &i, &val, 1);
    rio_invalidate_read(dgi);
    a = shim_ray(dst, "DBZ", 0, &na);
    g_assert_cmpint(na, ==, n0);
    g_free(a);

    /* dropping the short ray must not shift the data of the ones after it */
    g_assert_cmpint(rfm_shorten_ray0(src, dst, fmt, 40), ==, 0);
    dgi = load(file, 0, &nrays);
    for (r = 0; r < nrays; r++) {
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        if (r > 0) g_assert_cmpint(rio_write_ray(dgi), ==, 1);
    }
    g_assert_cmpint(rio_write_sweep_end(dgi), ==, 0);
    rio_invalidate_read(dgi);
    a = shim_ray(dst, "DBZ", 0, &na);           /* was ray 1 */
    g_assert_nonnull(a);
    g_assert_cmpint(na, ==, n1);
    for (i = 0; i < n1; i++) g_assert_true(same_val(a[i], b1[i]));
    g_free(a);
    g_free(b0);
    g_free(b1);
    g_free(src);
    g_free(dst);
}

/* ---- failray: a ray that was not taken over stops the save ---------- */
static void case_failray(void)
{
    const char *file = "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc";
    gchar *src = fixture(GROUND_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    gchar *a, *b;
    gsize la, lb;
    struct dd_general_info *dgi;
    int nrays, r, nc;

    g_assert_true(g_file_get_contents(src, &a, &la, NULL));
    g_assert_true(g_file_set_contents(dst, a, la, NULL));
    dgi = load(file, 0, &nrays);
    nc = dgi->dds->celv->number_cells;
    for (r = 0; r < nrays; r++) {
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        if (r == 3) dgi->dds->celv->number_cells = -1;     /* refused */
        g_assert_cmpint(rio_write_ray(dgi), ==, r == 3 ? 0 : 1);
        dgi->dds->celv->number_cells = nc;
    }
    g_assert_cmpint(rio_write_sweep_end(dgi), <, 0);
    g_assert_cmpstr(rio_last_write_error(), !=, "");
    g_assert_true(g_file_get_contents(dst, &b, &lb, NULL));
    g_assert_true(la == lb && memcmp(a, b, la) == 0);
    /* the next pass starts afresh */
    dgi = load(file, 0, &nrays);
    edit_pass(dgi, nrays, 0, NULL, NULL, 0);
    g_free(a); g_free(b); g_free(src); g_free(dst);
}

/* ---- si08: a value the native packing cannot hold survives ---------- */
static void case_si08(void)
{
    const char *file = "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc";
    gchar *src = fixture(GROUND_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    struct dd_general_info *dgi;
    float *b[2], *a[2], vals[2] = { 100.0f, 20.0f };
    int gates[2] = { 0, 1 };
    int nrays, nb, na, fn, i, k, changed = 0;
    const int rays[2] = { 1, 7 };

    /* DBZ packed as SI08, 0.5 dB steps: -63.5..63.5 dBZ */
    g_assert_cmpint(rfm_field_to_si08(src, dst, RFM_CF1, "DBZ", 0.5, 0.0),
                    ==, 0);
    for (k = 0; k < 2; k++) {
        b[k] = shim_ray(dst, "DBZ", rays[k], &nb);
        g_assert_nonnull(b[k]);
    }

    dgi = load(file, 0, &nrays);
    fn = dd_find_field(dgi, "DBZ");
    g_assert_cmpint(fn, >=, 0);
    edit_pass(dgi, nrays, fn, gates, vals, 2);
    /* ...and the user is told, naming the field */
    if (!strstr(rio_last_write_notice(), "DBZ"))
        g_error("no re-pack notice naming DBZ: '%s'", rio_last_write_notice());
    rio_invalidate_read(dgi);

    for (k = 0; k < 2; k++) {
        a[k] = shim_ray(dst, "DBZ", rays[k], &na);
        g_assert_nonnull(a[k]);
        g_assert_cmpint(na, ==, nb);
        if (isnan(a[k][0]))
            g_error("ray %d: the edited value %g (outside SI08 range) was "
                    "written as missing", rays[k], vals[0]);
        g_assert_cmpfloat(fabsf(a[k][0] - vals[0]), <=, 0.25);
        g_assert_cmpfloat(fabsf(a[k][1] - vals[1]), <=, 0.25);
        for (i = 2; i < nb; i++)
            if (!same_val(b[k][i], a[k][i]) &&
                !(fabsf(b[k][i] - a[k][i]) <= 1e-5f * fabsf(b[k][i])))
                changed++;
        g_free(a[k]);
        g_free(b[k]);
    }
    if (changed)
        g_error("%d unedited gates changed", changed);
    g_free(src);
    g_free(dst);
}

/* ---- absent: no all-missing field added to rays that lacked it ------- */
static void case_absent(void)
{
    const char *file = "cfrad2.20240903_120049.313_to_20240903_120613.852_SEAPOL_SUR.nc";
    gchar *src = fixture(VOLUME_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    struct dd_general_info *dgi;
    float val = 12.34f;
    int nrays, fn, g0 = 0;

    /* CfRadial-2 volume whose first sweep has no VEL */
    g_assert_cmpint(rfm_drop_field_in_sweep(src, dst, RFM_CF2, "VEL", 0),
                    ==, 0);
    g_assert_cmpint(rfm_sweep_has_field(dst, 0, "VEL"), ==, 0);
    g_assert_cmpint(rfm_sweep_has_field(dst, 1, "VEL"), ==, 1);

    dgi = load(file, 0, &nrays);
    g_assert_cmpint(dd_find_field(dgi, "VEL"), >=, 0);   /* volume-wide list */
    fn = dd_find_field(dgi, "DBZ");
    g_assert_cmpint(fn, >=, 0);
    edit_pass(dgi, nrays, fn, &g0, &val, 1);
    rio_invalidate_read(dgi);

    if (rfm_sweep_has_field(dst, 0, "VEL") != 0)
        g_error("an edit of DBZ added VEL to the sweep that had none");
    g_assert_cmpint(rfm_sweep_has_field(dst, 1, "VEL"), ==, 1);
    g_free(src);
    g_free(dst);
}

/* ---- longname: a 138-character field name round-trips ---------------- */
static void case_longname(void)
{
    const char *file = "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc";
    gchar *src = fixture(GROUND_CF1), *dst = g_build_filename(g_tmp, file, NULL);
    gchar *xs = g_strnfill(130, 'x'), *lname = g_strconcat("DBZLONG_", xs, NULL);
    struct dd_general_info *dgi;
    RioVolH vh;
    float val = 12.34f, *a;
    int nrays, fn, g0 = 0, nf0, nf1, f, n = 0, ng;

    g_assert_cmpint(strlen(lname), ==, 138);
    g_assert_cmpint(rfm_rename_field(src, dst, RFM_CF1, "DBZ", lname), ==, 0);
    vh = rio_vol_open(dst);
    g_assert_nonnull(vh);
    nf0 = rio_vol_nfields(vh);
    g_assert_cmpint(shim_field(vh, lname), >=, 0);
    rio_vol_close(vh);

    dgi = load(file, 0, &nrays);
    fn = dd_find_field(dgi, "DBZLONG_");
    g_assert_cmpint(fn, >=, 0);
    edit_pass(dgi, nrays, fn, &g0, &val, 1);
    rio_invalidate_read(dgi);

    vh = rio_vol_open(dst);
    g_assert_nonnull(vh);
    nf1 = rio_vol_nfields(vh);
    for (f = 0; f < nf1; f++)
        if (g_str_has_prefix(rio_vol_field_name(vh, f), "DBZLONG_")) {
            g_printerr("field %d: %s\n", f, rio_vol_field_name(vh, f));
            n++;
        }
    rio_vol_close(vh);
    if (nf1 != nf0 || n != 1)
        g_error("%d fields before, %d after; %d named DBZLONG_*", nf0, nf1, n);
    a = shim_ray(dst, lname, 1, &ng);
    g_assert_nonnull(a);
    g_assert_cmpfloat(fabsf(a[0] - val), <, 0.006);   /* edited in place */
    g_free(a);
    g_free(lname);
    g_free(xs);
    g_free(src);
    g_free(dst);
}

static void action(GtkWidget *main_window, gpointer user_data)
{
    (void)main_window;
    (void)user_data;
    if (!strcmp(g_case, "gates"))
        case_gates();
    else if (!strcmp(g_case, "ragged"))
        case_ragged(RFM_CF1);
    else if (!strcmp(g_case, "ragged_cf2"))
        case_ragged(RFM_CF2);
    else if (!strcmp(g_case, "si08"))
        case_si08();
    else if (!strcmp(g_case, "absent"))
        case_absent();
    else if (!strcmp(g_case, "longname"))
        case_longname();
    else if (!strcmp(g_case, "failray"))
        case_failray();
    else
        g_error("unknown case %s", g_case);
    g_message("[write_edges:%s] ok", g_case);
}

int main(int argc, char *argv[])
{
    gchar *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_case = argv[1];
    g_tmp = g_dir_make_tmp("soloiv_wedge_XXXXXX", NULL);
    g_assert_nonnull(g_tmp);
    appid = g_strdup_printf("org.lrose.soloiv.test.writeedges.%s", g_case);
    rc = test_app_runner_run(appid, action, NULL);
    g_free(appid);
    {
        GDir *d = g_dir_open(g_tmp, 0, NULL);
        const char *n;
        while (d && (n = g_dir_read_name(d))) {
            gchar *p = g_build_filename(g_tmp, n, NULL);
            g_remove(p);
            g_free(p);
        }
        if (d) g_dir_close(d);
        g_rmdir(g_tmp);
    }
    return rc;
}
