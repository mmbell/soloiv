/* test_radx_write_new_field.c
 *
 * Issue #25 (writer half of "duplicate X in NEWF"): a field the editor adds
 * to a free parm[] slot must be written to the file, under its own name,
 * next to the untouched source fields -- in every source format.
 *
 * The editor side (se_establish_field filling the slot and counting it in
 * dgi->num_parms) is mimicked here directly, so this checks only the rio
 * writer: rio_write_ray must create the field on every ray, and
 * rio_write_sweep_end must write it in the source's own format and name.
 * Also: a slot whose 8-char name no longer matches the source field it was
 * read from is a NEW field -- the source field is not overwritten.
 *
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "radar_io.h"
#include "test_app_runner.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define MAXG 8192

static const char *fixture_root(void)
{
    const char *e = g_getenv("SOLOIV_FIXTURE_DIR");
    return (e && *e) ? e : SOLOIV_FIXTURE_DIR;
}

/* Every ray of field `name` of dir/file, as physical values (g_free). */
static float *read_field(int win, const char *dslash, const char *file,
                         const char *name, int *nrays, int *ncells, float *bad)
{
    struct dd_general_info *dgi = dd_window_dgi(win);
    float *v;
    int r, fn, nc;

    rio_invalidate_read(dgi);
    g_strlcpy(dgi->directory_name, dslash, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = 0;
    *nrays = dd_absorb_header_info(dgi);
    if (*nrays < 1) return NULL;
    if ((fn = dd_find_field(dgi, (char *)name)) < 0) return NULL;
    nc = *ncells = dgi->dds->celv->number_cells;
    g_assert_cmpint(nc, <=, MAXG);
    v = g_new(float, (gsize)*nrays * nc);
    for (r = 0; r < *nrays; r++) {
        int ndx = fn, g1 = 1, n = nc;
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        dd_givfld(dgi, &ndx, &g1, &n, v + (gsize)r * nc, bad);
    }
    rio_invalidate_read(dgi);
    return v;
}

/* Put a copy of slot `src` in a new slot named `dst`, the way
 * se_establish_field does once it is fixed. Returns the new slot. */
static int add_slot(struct dd_general_info *dgi, int src, const char *dst)
{
    DDS_PTR dds = dgi->dds;
    int fn = dgi->num_parms;
    g_assert_cmpint(fn, <, MAX_PARMS);
    memcpy(dds->parm[fn], dds->parm[src], sizeof(struct parameter_d));
    memset(dds->parm[fn]->parameter_name, 0, 8);
    strncpy(dds->parm[fn]->parameter_name, dst, 8);
    dd_alloc_data_field(dgi, fn);
    dds->number_cells[fn] = dds->number_cells[src];
    dds->field_present[fn] = YES;
    dgi->num_parms = fn + 1;
    dds->radd->num_parameter_des = fn + 1;
    return fn;
}

static void new_field_check(const char *label, int win, const char *reldir)
{
    struct dd_general_info *dgi = dd_window_dgi(win);
    gchar *src = g_build_filename(fixture_root(), reldir, NULL);
    char *tmp = g_dir_make_tmp("soloiv_newf_XXXXXX", NULL);
    gchar *file = NULL, *dslash, *buf = NULL;
    gsize len = 0;
    GDir *d;
    const char *name;
    float *dbz0, *vel0, *t, bad;
    int nr, nc, r, i, fdbz, fvel, fnew, nr2, nc2, nfiles = 0;

    g_assert_nonnull(tmp);
    d = g_dir_open(src, 0, NULL);
    g_assert_nonnull(d);
    while ((name = g_dir_read_name(d)))
        if (name[0] != '.') { file = g_strdup(name); break; }
    g_dir_close(d);
    {
        gchar *from = g_build_filename(src, file, NULL);
        gchar *to = g_build_filename(tmp, file, NULL);
        g_assert_true(g_file_get_contents(from, &buf, &len, NULL));
        g_assert_true(g_file_set_contents(to, buf, len, NULL));
        g_free(buf);
        g_free(from);
        g_free(to);
    }
    dslash = g_strdup_printf("%s/", tmp);

    dbz0 = read_field(win, dslash, file, "DBZ", &nr, &nc, &bad);
    vel0 = read_field(win, dslash, file, "VEL", &nr, &nc, &bad);
    g_assert_nonnull(dbz0);
    g_assert_nonnull(vel0);

    /* edit pass: NEWF = DBZ in a new slot; the VEL slot renamed to "VELX"
     * (a different field now) holds VEL's data */
    g_strlcpy(dgi->directory_name, dslash, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = 0;
    g_assert_cmpint(dd_absorb_header_info(dgi), ==, nr);
    fdbz = dd_find_field(dgi, "DBZ");
    fvel = dd_find_field(dgi, "VEL");
    g_assert_cmpint(fdbz, >=, 0);
    g_assert_cmpint(fvel, >=, 0);
    fnew = add_slot(dgi, fdbz, "NEWF");
    memset(dgi->dds->parm[fvel]->parameter_name, 0, 8);
    strncpy(dgi->dds->parm[fvel]->parameter_name, "VELX", 8);
    for (r = 0; r < nr; r++) {
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        memcpy(dgi->dds->qdat_ptrs[fnew], dgi->dds->qdat_ptrs[fdbz],
               sizeof(short) * nc);
        g_assert_cmpint(rio_write_ray(dgi), ==, 1);
    }
    g_assert_cmpint(rio_write_sweep_end(dgi), ==, 0);

    /* one file, the original name */
    d = g_dir_open(tmp, 0, NULL);
    while ((name = g_dir_read_name(d))) {
        nfiles++;
        g_assert_cmpstr(name, ==, file);
    }
    g_dir_close(d);
    g_assert_cmpint(nfiles, ==, 1);

    t = read_field(win, dslash, file, "NEWF", &nr2, &nc2, &bad);
    g_assert_nonnull(t);                        /* NEWF was written */
    g_assert_cmpint(nr2, ==, nr);
    g_assert_cmpint(nc2, ==, nc);
    for (i = 0; i < nr * nc; i++)
        g_assert_cmpfloat(t[i], ==, dbz0[i]);
    g_free(t);
    t = read_field(win, dslash, file, "DBZ", &nr2, &nc2, &bad);
    g_assert_nonnull(t);
    g_assert_cmpmem(t, sizeof(float) * nr * nc, dbz0, sizeof(float) * nr * nc);
    g_free(t);
    t = read_field(win, dslash, file, "VELX", &nr2, &nc2, &bad);
    g_assert_nonnull(t);                        /* re-named slot: new field */
    g_assert_cmpmem(t, sizeof(float) * nr * nc, vel0, sizeof(float) * nr * nc);
    g_free(t);
    /* ...and VEL itself was not written under the old name */
    g_assert_null(read_field(win, dslash, file, "VEL", &nr2, &nc2, &bad));
    g_message("[new_field:%s] NEWF and VELX written in place", label);

    {
        gchar *p = g_build_filename(tmp, file, NULL);
        g_remove(p);
        g_free(p);
    }
    g_rmdir(tmp);
    g_free(dbz0);
    g_free(vel0);
    g_free(dslash);
    g_free(file);
    g_free(tmp);
    g_free(src);
}

static void new_field_action(GtkWidget *main_window, gpointer user_data)
{
    (void)main_window;
    (void)user_data;
    new_field_check("cf1", 4, "ground/cf1");
    new_field_check("cf2", 5, "ground/cf2");
    new_field_check("dorade", 6, "ground/dorade");
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.newfield",
                               new_field_action, NULL);
}
