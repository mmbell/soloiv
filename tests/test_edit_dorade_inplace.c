/* test_edit_dorade_inplace.c
 *
 * Issue #25: a DORADE sweep file is edited in place.
 *
 * Today the Radx writer gives its DORADE output a new "_v-9999" version
 * suffix, so an edit leaves the original swp.*_v<NNN> file untouched and
 * adds a second file for the same sweep -- the editor and the display then
 * disagree about which one is current.
 *
 * Desired behaviour pinned here: after "OK Do It!" the original
 * swp.*_v<NNN> name is still the ONLY sweep file (no "_v-9999"), it is still
 * a DORADE file, it holds the edit, and a field that was not edited is
 * bit-for-bit unchanged.
 *
 * Registered twice: with the default (Radx) DORADE path, and with
 * SOLOIV_DORADE_LEGACY=1 (the legacy DORADE reader/writer).
 *
 * Usage: test_edit_dorade_inplace [ground|airborne]   (default ground)
 * cwd = tests/fixtures; main() stages a private copy and chdirs into it.
 */

#include <math.h>
#include "test_edit_gui.h"
#include "test_edit_nc.h"

#define EDITED   "VEL"
#define UNEDITED "DBZ"
#define ASSIGNED 63.0f

static char *g_tmpdir;
static char *g_orig;
static const char *g_set = "ground";

/* gates holding the assigned value */
static long count_assigned(const TegSweep *s)
{
    long n = 0, i, tot = (long)s->nrays * s->ncells;
    for (i = 0; i < tot; i++)
        if (s->v[i] != s->bad && fabsf(s->v[i] - ASSIGNED) < 0.5f) n++;
    return n;
}

static void dorade_action(GtkWidget *main_window, gpointer user_data)
{
    TegSweep *vel0, *dbz0, *t;
    GPtrArray *files;
    gchar *names, *path;
    guint i;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    vel0 = teg_read_field(g_tmpdir, g_orig, EDITED, 0);
    dbz0 = teg_read_field(g_tmpdir, g_orig, UNEDITED, 0);
    g_assert_nonnull(vel0);
    g_assert_nonnull(dbz0);
    g_assert_cmpint(count_assigned(vel0), ==, 0);

    /* assign-value works on the whole ray; unconditional-delete needs a boundary */
    teg_do_it(0, "assign-value of 63.0 in " EDITED "\n");

    /* ---- the original name is the only sweep file ---- */
    files = teg_list_dir(g_tmpdir);
    names = teg_join_names(files);
    TEG_CHECK(files->len == 1 && !g_strcmp0(g_ptr_array_index(files, 0), g_orig),
              "directory should hold only the original '%s' but holds %u: [%s]",
              g_orig, files->len, names);
    for (i = 0; i < files->len; i++)
        TEG_CHECK(!strstr(g_ptr_array_index(files, i), "_v-9999"),
                  "an edit produced a '_v-9999' file: %s",
                  (char *)g_ptr_array_index(files, i));
    g_free(names);
    g_ptr_array_unref(files);

    path = g_build_filename(g_tmpdir, g_orig, NULL);
    TEG_CHECK(teg_file_format(path) == TEG_FMT_DORADE,
              "'%s' is no longer a DORADE file (%s)", g_orig,
              teg_format_name(teg_file_format(path)));
    g_free(path);

    /* ---- the edit is in it; the untouched field is exactly as it was ---- */
    t = teg_read_field(g_tmpdir, g_orig, EDITED, 0);
    TEG_CHECK(t != NULL, "'%s' unreadable after the edit", g_orig);
    if (t) {
        long tot = (long)t->nrays * t->ncells;
        TEG_CHECK(count_assigned(t) == tot,
                  EDITED ": only %ld of %ld gates hold the assigned value in "
                  "'%s' (edit not in the original file)",
                  count_assigned(t), tot, g_orig);
        teg_sweep_free(t);
    }
    t = teg_read_field(g_tmpdir, g_orig, UNEDITED, 0);
    TEG_CHECK(t && t->nrays == dbz0->nrays && t->ncells == dbz0->ncells &&
              !memcmp(t->v, dbz0->v, sizeof(float) * (gsize)t->nrays * t->ncells),
              UNEDITED " (not edited) changed");
    teg_sweep_free(t);

    teg_sweep_free(vel0);
    teg_sweep_free(dbz0);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *rel, *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_set = argv[1];

    rel = g_strdup_printf("%s/dorade", g_set);
    g_tmpdir = teg_stage_copy(rel);
    g_free(rel);
    g_orig = teg_first_file(g_tmpdir, "swp.");
    g_assert_nonnull(g_orig);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.doradeinplace.%s", g_set);
    rc = test_app_runner_run(appid, dorade_action, NULL);
    g_free(appid);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
