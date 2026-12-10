/* test_edit_copy_field.c
 *
 * Issue #25: copying a field ("duplicate DBZ in NEWF") must create a real,
 * persisted, listed field.
 *
 * Two bugs, both pinned here by driving the real Editor ("OK Do It!"):
 *
 *  1. se_establish_field (editor/se_catch_all.c) fills a free parm[] slot
 *     but never bumps dgi->num_parms. The Radx writer walks num_parms, so the
 *     new field is never written, and solo_gen_parameter_list (which also
 *     walks num_parms) never lists it.
 *  2. The destination lookup there is a PREFIX strncmp(dst, parm_name, nd),
 *     so "Z" matches the existing "ZDR": "duplicate VEL in Z" silently
 *     overwrites ZDR instead of creating Z.
 *
 * Also: a destination name longer than the 8-character parameter name must
 * not crash (the test is meant to stay ASan-clean) or disturb other fields.
 *
 * Desired behaviour pinned: the edit rewrites the ORIGINAL file in place
 * (no new file in the directory) and that file holds the new field.
 *
 * Usage: test_edit_copy_field [cf1|cf2]   (default cf1; ground fixture,
 * which has DBZ, VEL and ZDR). cwd = tests/fixtures.
 */

#include "test_edit_gui.h"
#include "test_edit_nc.h"

static char *g_tmpdir;
static char *g_orig;
static const char *g_fmt = "cf1";

static gboolean listed(int frame, const char *name)
{
    struct solo_perusal_info *spi;
    struct solo_list_mgmt *lm;
    int i;

    solo_gen_parameter_list(frame);
    spi = solo_return_winfo_ptr();
    lm = spi->list_parameters;
    for (i = 0; i < lm->num_entries; i++)
        if (!strcmp(solo_list_entry(lm, i), name))
            return TRUE;
    return FALSE;
}

static gchar *listed_all(int frame)
{
    struct solo_perusal_info *spi;
    struct solo_list_mgmt *lm;
    GString *s = g_string_new("");
    int i;

    solo_gen_parameter_list(frame);
    spi = solo_return_winfo_ptr();
    lm = spi->list_parameters;
    for (i = 0; i < lm->num_entries; i++)
        g_string_append_printf(s, "%s%s", i ? " " : "", solo_list_entry(lm, i));
    return g_string_free(s, FALSE);
}

static gboolean same_data(const TegSweep *a, const TegSweep *b)
{
    return a && b && a->nrays == b->nrays && a->ncells == b->ncells &&
           !memcmp(a->v, b->v, sizeof(float) * (gsize)a->nrays * a->ncells);
}

static void check_one_file(const char *when)
{
    GPtrArray *files = teg_list_dir(g_tmpdir);
    gchar *names = teg_join_names(files);
    TEG_CHECK(files->len == 1 && !g_strcmp0(g_ptr_array_index(files, 0), g_orig),
              "%s: directory should hold only the original '%s' but holds %u: [%s]",
              when, g_orig, files->len, names);
    g_free(names);
    g_ptr_array_unref(files);
}

static void copy_action(GtkWidget *main_window, gpointer user_data)
{
    TegSweep *dbz0, *vel0, *zdr0, *t;
    gchar *path, *all;
    int gid, vid;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    dbz0 = teg_read_field(g_tmpdir, g_orig, "DBZ", 0);
    vel0 = teg_read_field(g_tmpdir, g_orig, "VEL", 0);
    zdr0 = teg_read_field(g_tmpdir, g_orig, "ZDR", 0);
    g_assert_nonnull(dbz0);
    g_assert_nonnull(vel0);
    g_assert_nonnull(zdr0);
    g_assert_false(same_data(vel0, zdr0));      /* else the Z test is blind */
    g_assert_false(same_data(dbz0, zdr0));

    /* ---- 1. duplicate DBZ in NEWF ---- */
    teg_do_it(0, "duplicate DBZ in NEWF\n");
    check_one_file("after 'duplicate DBZ in NEWF'");

    path = g_build_filename(g_tmpdir, g_orig, NULL);
    if (teg_file_format(path) != TEG_FMT_DORADE) {
        int nc = 0;
        if (nc_open(path, NC_NOWRITE, &nc) == NC_NOERR) {
            TEG_CHECK(teg_nc_find_var(nc, "NEWF", &gid, &vid),
                      "NEWF variable is not in the written file '%s'", g_orig);
            nc_close(nc);
        }
    }
    g_free(path);

    t = teg_read_field(g_tmpdir, g_orig, "NEWF", 0);
    TEG_CHECK(t != NULL, "NEWF is not in the written file '%s'", g_orig);
    TEG_CHECK(same_data(t, dbz0), "NEWF does not equal DBZ in '%s'", g_orig);
    teg_sweep_free(t);

    t = teg_read_field(g_tmpdir, g_orig, "DBZ", 0);
    TEG_CHECK(same_data(t, dbz0), "the source field DBZ changed");
    teg_sweep_free(t);

    /* after the replot the frame's own dgi must list the new field */
    test_app_runner_pump(30);
    all = listed_all(0);
    TEG_CHECK(listed(0, "NEWF"),
              "solo_gen_parameter_list(0) does not list NEWF: [%s]", all);
    g_free(all);

    /* ---- 2. duplicate VEL in Z must not clobber ZDR ---- */
    teg_do_it(0, "duplicate VEL in Z\n");
    check_one_file("after 'duplicate VEL in Z'");

    t = teg_read_field(g_tmpdir, g_orig, "ZDR", 0);
    TEG_CHECK(same_data(t, zdr0),
              "ZDR was overwritten by 'duplicate VEL in Z' (prefix match)");
    teg_sweep_free(t);

    t = teg_read_field(g_tmpdir, g_orig, "Z", 0);
    TEG_CHECK(t != NULL, "new field Z is not in the written file '%s'", g_orig);
    TEG_CHECK(same_data(t, vel0), "field Z does not equal VEL");
    teg_sweep_free(t);

    t = teg_read_field(g_tmpdir, g_orig, "NEWF", 0);
    TEG_CHECK(t != NULL && same_data(t, dbz0),
              "NEWF did not survive the second edit");
    teg_sweep_free(t);

    /* ---- 3. an over-long destination name must not crash ---- */
    teg_do_it(0, "duplicate DBZ in ABCDEFGHIJ\n");
    check_one_file("after 'duplicate DBZ in ABCDEFGHIJ'");

    t = teg_read_field(g_tmpdir, g_orig, "DBZ", 0);
    TEG_CHECK(same_data(t, dbz0), "DBZ changed by the 10-character-name copy");
    teg_sweep_free(t);
    t = teg_read_field(g_tmpdir, g_orig, "ZDR", 0);
    TEG_CHECK(same_data(t, zdr0), "ZDR changed by the 10-character-name copy");
    teg_sweep_free(t);

    teg_sweep_free(dbz0);
    teg_sweep_free(vel0);
    teg_sweep_free(zdr0);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *rel, *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_fmt = argv[1];

    rel = g_strdup_printf("ground/%s", g_fmt);
    g_tmpdir = teg_stage_copy(rel);
    g_free(rel);
    g_orig = teg_first_file(g_tmpdir, NULL);
    g_assert_nonnull(g_orig);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.copyfield.%s", g_fmt);
    rc = test_app_runner_run(appid, copy_action, NULL);
    g_free(appid);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
