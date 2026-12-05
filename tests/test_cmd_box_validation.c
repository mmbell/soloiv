/* test_cmd_box_validation.c
 *
 * Issue #25: the editor's two command boxes are not validated.
 *
 *  (a) A per-ray command (despeckle, ...) typed into the ONE-TIME box.  The
 *      one-time list is performed once per sweep, outside the ray loop, with
 *      stale loop state (finish_up from the previous run), so the command
 *      silently does nothing.  It must be rejected: a message, and
 *      seds->punt = YES with nothing edited.
 *
 *  (c) An EMPTY for-each-ray box.  se_process_data returned as soon as it saw
 *      no for-each-ray commands, before the one-time list was even read, so a
 *      one-time setting alone ("a-speckle is 5") was never applied.
 *
 * Both go through the real entry point, se_process_data, exactly as the Do It
 * button calls it, on a private writable copy of the airborne CfRadial-2
 * fixture (the editor rewrites sweeps in place).  Case (c) runs first: it
 * touches no data.  (The no-crash check for keywords without a command
 * template, case (b), is test_cmd_no_template.)
 *
 * cwd = a private copy of the fixture, set up in main() before the app
 * starts so the sweep is discovered and loaded into frame 0 at startup.
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "solo_editor_structs.h"
#include "ui.h"
#include "test_app_runner.h"
#include "edit_cmd_helpers.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define CF2_FILE "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"

static char *tmpdir;
static char *orig_bytes;
static gsize orig_len;
static int n_fail;
extern GString *gs_complaints;

#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

/* Drive Do It with the given box contents. */
static void do_it(const char *fer, const char *oto)
{
    struct solo_edit_stuff *seds = return_sed_stuff();

    g_free(seds->fer_lines);
    g_free(seds->oto_lines);
    seds->fer_lines = g_strdup(fer);
    seds->oto_lines = g_strdup(oto);
    seds->modified = NO;
    se_process_data(0, NULL, 0, 0, 0, 0.0, 0);
}

static void validation_action(GtkWidget *main_window, gpointer user_data)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    gchar *after = NULL;
    gsize alen = 0;
    char path[512];

    (void)main_window;
    (void)user_data;

    /* the editor widget supplies the sweep start/stop times Do It reads */
    show_edit_widget(NULL, GINT_TO_POINTER(0));
    test_app_runner_pump(20);

    /* ---- (c) empty for-each-ray box + a one-time setting ---- */
    seds->a_speckle = 3;
    do_it("", "a-speckle is 5");
    if (seds->a_speckle != 5)
        FAIL("(c) with an empty for-each-ray box, \"a-speckle is 5\" in the "
             "one-time box was not applied (a_speckle = %d)", seds->a_speckle);

    /* ---- (a) per-ray command in the one-time box ---- */
    /* A per-ray command in the one-time box, alongside a for-each-ray edit
     * that writes the sweep.  ("clear-bad-flags" stands in for despeckle:
     * despeckle trips over the editor having no sweep loaded yet when the
     * one-time list runs and punts for that unrelated reason, so it cannot
     * tell rejection from accident; clear-bad-flags passes straight through
     * today.)  The one-time box must reject the per-ray command and punt, so
     * the edit never runs. */
    do_it("assign-value 7 to DBZ", "clear-bad-flags");
    if (seds->punt != YES)
        FAIL("(a) a per-ray command in the one-time box was not rejected "
             "(punt = %d)", seds->punt);
    if (seds->modified)
        FAIL("(a) a per-ray command in the one-time box let the edit run");

    g_snprintf(path, sizeof(path), "%s/%s", tmpdir, CF2_FILE);
    if (!g_file_get_contents(path, &after, &alen, NULL) ||
        alen != orig_len || memcmp(after, orig_bytes, alen) != 0)
        FAIL("(a) the sweep file was rewritten");
    g_free(after);

    if (n_fail)
        g_error("%d command-box validation failures (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    char *src, *dst;

    g_test_init(&argc, &argv, NULL);

    /* private writable copy of the sweep; the app discovers it from cwd */
    tmpdir = g_dir_make_tmp("soloiv_cmdbox_XXXXXX", NULL);
    g_assert_nonnull(tmpdir);
    src = g_build_filename(SOLOIV_FIXTURE_DIR, "airborne", "cf2", CF2_FILE,
                           NULL);
    dst = g_build_filename(tmpdir, CF2_FILE, NULL);
    g_assert_true(g_file_get_contents(src, &orig_bytes, &orig_len, NULL));
    g_assert_true(g_file_set_contents(dst, orig_bytes, orig_len, NULL));
    g_free(src);
    g_free(dst);
    g_assert_cmpint(g_chdir(tmpdir), ==, 0);

    return test_app_runner_run("org.lrose.soloiv.test.cmdboxvalidation",
                               validation_action, NULL);
}
