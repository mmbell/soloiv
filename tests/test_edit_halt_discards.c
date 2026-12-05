/* test_edit_halt_discards.c
 *
 * Issue #25: the editor writes each edited ray back into the cached source
 * volume (rio_write_ray) and only puts that volume on disk when the sweep is
 * flushed (rio_write_sweep_end). A HALTed edit never flushes. Then:
 *
 *   - the file on disk must be untouched (nothing was written), and
 *   - the next rio_read_header of the same file must re-open it from disk,
 *     not serve the half-edited cached volume -- otherwise the next Do It
 *     (or the display) would see, and could write back, edits the user
 *     stopped.
 *
 * Also: after that re-read, a flush with no ray written writes nothing.
 *
 * Works on a private copy of the ground CfRadial-1 and DORADE fixtures.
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

static const char *fixture_root(void)
{
    const char *e = g_getenv("SOLOIV_FIXTURE_DIR");
    return (e && *e) ? e : SOLOIV_FIXTURE_DIR;
}

static gboolean same_bytes(const char *path, const gchar *ref, gsize ref_len)
{
    gchar *buf = NULL;
    gsize len = 0;
    gboolean eq;
    if (!g_file_get_contents(path, &buf, &len, NULL)) return FALSE;
    eq = len == ref_len && memcmp(buf, ref, len) == 0;
    g_free(buf);
    return eq;
}

/* Gate 0..n-1 of field 0 on the current ray, as physical values. */
static int ray_vals(struct dd_general_info *dgi, float *vals, int cap, float *bad)
{
    int ndx = 0, g1 = 1, n = dgi->dds->celv->number_cells;
    if (n > cap) n = cap;
    dd_givfld(dgi, &ndx, &g1, &n, vals, bad);
    return n;
}

static void halt_check(const char *label, int win, const char *reldir)
{
    struct dd_general_info *dgi = dd_window_dgi(win);
    gchar *src = g_build_filename(fixture_root(), reldir, NULL);
    char *tmp = g_dir_make_tmp("soloiv_halt_XXXXXX", NULL);
    GDir *d;
    const char *name;
    gchar *file = NULL, *path, *orig = NULL, *dslash;
    gsize orig_len = 0;
    float vals0[8192], vals[8192], bad;
    int nrays, r, i, n0, n, ngood0 = 0, nbad_after = 0;

    /* stage a private copy */
    g_assert_nonnull(tmp);
    d = g_dir_open(src, 0, NULL);
    g_assert_nonnull(d);
    while ((name = g_dir_read_name(d)))
        if (name[0] != '.') { file = g_strdup(name); break; }
    g_dir_close(d);
    g_assert_nonnull(file);
    {
        gchar *from = g_build_filename(src, file, NULL);
        g_assert_true(g_file_get_contents(from, &orig, &orig_len, NULL));
        g_free(from);
    }
    path = g_build_filename(tmp, file, NULL);
    g_assert_true(g_file_set_contents(path, orig, orig_len, NULL));
    dslash = g_strdup_printf("%s/", tmp);

    /* read the sweep and "edit" it: every gate of field 0 deleted, every ray
     * written back with rio_write_ray -- but the sweep is never flushed */
    g_strlcpy(dgi->directory_name, dslash, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = 0;
    nrays = dd_absorb_header_info(dgi);
    g_assert_cmpint(nrays, >, 10);
    for (r = 0; r < nrays; r++) {
        short *q;
        g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
        if (r == 0) {
            n0 = ray_vals(dgi, vals0, 8192, &bad);
            for (i = 0; i < n0; i++) if (vals0[i] != bad) ngood0++;
        }
        q = (short *)dgi->dds->qdat_ptrs[0];
        for (i = 0; i < dgi->dds->celv->number_cells; i++)
            q[i] = (short)dgi->dds->parm[0]->bad_data;
        g_assert_cmpint(rio_write_ray(dgi), ==, 1);
    }
    g_assert_cmpint(ngood0, >, 0);          /* ray 0 really had data */

    /* HALT: no rio_write_sweep_end. Nothing may have reached the disk. */
    g_assert_true(same_bytes(path, orig, orig_len));

    /* the next header read of the same file re-opens it from disk */
    g_assert_cmpint(dd_absorb_header_info(dgi), ==, nrays);
    g_assert_cmpint(dd_absorb_ray_info(dgi), >=, 1);
    n = ray_vals(dgi, vals, 8192, &bad);
    g_assert_cmpint(n, ==, n0);
    for (i = 0; i < n; i++) {
        if (vals[i] == bad && vals0[i] != bad) nbad_after++;
    }
    g_message("[halt:%s] %d rays edited, not flushed; ray 0 after re-read: "
              "%d of %d formerly good gates bad", label, nrays, nbad_after,
              ngood0);
    g_assert_cmpint(nbad_after, ==, 0);
    g_assert_cmpmem(vals, sizeof(float) * n, vals0, sizeof(float) * n0);

    /* a flush with nothing written must not write either */
    rio_write_sweep_end(dgi);
    g_assert_true(same_bytes(path, orig, orig_len));

    rio_invalidate_read(dgi);
    g_remove(path);
    g_rmdir(tmp);
    g_free(path);
    g_free(dslash);
    g_free(orig);
    g_free(file);
    g_free(tmp);
    g_free(src);
}

static void halt_action(GtkWidget *main_window, gpointer user_data)
{
    (void)main_window;
    (void)user_data;
    halt_check("cf1", 4, "ground/cf1");
    halt_check("dorade", 5, "ground/dorade");
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.haltdiscards",
                               halt_action, NULL);
}
