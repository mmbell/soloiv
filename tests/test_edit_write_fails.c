/* test_edit_write_fails.c
 *
 * An edit that cannot be written must not fail silently.
 *
 *   rodir   The sweep's directory is read-only, so the Radx writer cannot
 *           create its temp file and the write fails.
 *   rofile  The sweep file is read-only (chmod a-w) but its directory is
 *           writable. Radx would write a temp file and rename it over the
 *           target -- which succeeds -- so the editor must refuse first.
 *
 * Either way, an "OK Do It!" must
 *   (a) raise a message naming the file,
 *   (b) leave the file byte-for-byte as it was, and
 *   (c) leave no undo entry (nothing was changed).
 *
 * Usage: test_edit_write_fails [rodir|rofile]   (default rodir)
 * cwd = tests/fixtures; main() stages a private copy and moves into it.
 */

#include <sys/stat.h>

#include "test_edit_gui.h"

static char *g_tmpdir;
static char *g_orig;
static const char *g_mode = "rodir";

static void write_fails_action(GtkWidget *main_window, gpointer user_data)
{
    gchar *path, *before = NULL, *after = NULL, *msgs;
    gsize nbefore = 0, nafter = 0;
    gboolean undone;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    path = g_build_filename(g_tmpdir, g_orig, NULL);
    g_assert_true(g_file_get_contents(path, &before, &nbefore, NULL));
    if (!strcmp(g_mode, "rofile"))
        g_assert_cmpint(chmod(path, 0444), ==, 0);
    else
        g_assert_cmpint(chmod(g_tmpdir, 0555), ==, 0);

    msgs = teg_do_it_msgs(0, "despeckle VEL\n");
    g_message("[write_fails:%s] messages: %s", g_mode, msgs);

    chmod(g_tmpdir, 0755);
    chmod(path, 0644);

    TEG_CHECK(strstr(msgs, g_orig) != NULL,
              "(a) no message naming '%s' after a failed write: '%s'",
              g_orig, msgs);
    g_assert_true(g_file_get_contents(path, &after, &nafter, NULL));
    TEG_CHECK(nafter == nbefore && !memcmp(after, before, nbefore),
              "(b) '%s' changed although the edit could not be written",
              g_orig);
    undone = se_undo_pop_restore();
    TEG_CHECK(!undone, "(c) a failed edit left an undo entry");

    g_free(msgs);
    g_free(before);
    g_free(after);
    g_free(path);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_mode = argv[1];

    g_tmpdir = teg_stage_copy("ground/cf1");
    g_orig = teg_first_file(g_tmpdir, NULL);
    g_assert_nonnull(g_orig);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.writefails.%s", g_mode);
    rc = test_app_runner_run(appid, write_fails_action, NULL);
    g_free(appid);
    teg_enter("/");
    chmod(g_tmpdir, 0755);
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
