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
 *  (d) Settings soloii parses but never uses (min-bad-count, ...) must say
 *      so, once, in a message the user sees -- not once per ray into the
 *      complaints buffer, which a successful edit never displays.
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
#include "soloiv_core_protos.h"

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

/* Text of every "SoloIV Message" popup, which are then closed. */
static gchar *collect_messages(void)
{
    GString *out = g_string_new("");
    GListModel *tl = gtk_window_get_toplevels();
    guint i, n = g_list_model_get_n_items(tl);
    GPtrArray *kill = g_ptr_array_new();

    for (i = 0; i < n; i++) {
        GtkWindow *w = g_list_model_get_item(tl, i);
        const char *t = gtk_window_get_title(w);
        if (t && !strcmp(t, "SoloIV Message")) {
            GtkWidget *c;
            for (c = gtk_widget_get_first_child(gtk_window_get_child(w)); c;
                 c = gtk_widget_get_next_sibling(c))
                if (GTK_IS_LABEL(c))
                    g_string_append_printf(out, "[%s] ",
                                           gtk_label_get_text(GTK_LABEL(c)));
            g_ptr_array_add(kill, w);
        }
        g_object_unref(w);
    }
    for (i = 0; i < kill->len; i++)
        gtk_window_destroy(g_ptr_array_index(kill, i));
    g_ptr_array_free(kill, TRUE);
    return g_string_free(out, FALSE);
}

static int count_substr(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle))
        n++;
    return n;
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

    /* ---- (d) a no-op setting is reported once, visibly ---- */
    g_free(collect_messages());
    do_it("assign-value 7 to DBZ\nmin-bad-count is 3 gates",
          "min-bad-count is 4 gates");
    test_app_runner_pump(10);
    {
        gchar *m = collect_messages();
        int n = count_substr(m, "min-bad-count has no effect");
        if (n != 1)
            FAIL("(d) expected one \"min-bad-count has no effect\" message, "
                 "got %d: %s", n, m);
        g_free(m);
    }
    /* (d) edited the sweep; restore it so (a) can check for a rewrite */
    g_snprintf(path, sizeof(path), "%s/%s", tmpdir, CF2_FILE);
    g_assert_true(g_file_set_contents(path, orig_bytes, orig_len, NULL));
    se_invalidate_read_caches(0);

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

    /* ---- (e) commands that name other input or output than the edit uses.
     * The one-time list runs after the sweeps have been chosen, so these
     * would be ignored and the frame's own sweep edited in place. */
    {
        static const char *input[] = {
            "sweep-directory is /nonexistent/other", "radar-names OTHER",
            "first-sweep 09/07/22:12:53:00", "last-sweep last", "version 2",
            "new-version", "no-new-version",
        };
        int i;
        for (i = 0; i < (int)G_N_ELEMENTS(input); i++) {
            gchar *m;
            g_free(collect_messages());
            do_it("assign-value 9 to DBZ", input[i]);
            test_app_runner_pump(5);
            m = collect_messages();
            if (count_substr(m, "is not used in soloiv") != 1)
                FAIL("(e) \"%s\": no message that it is unused: %s",
                     input[i], m);
            g_free(m);
            if (seds->punt != YES || seds->modified)
                FAIL("(e) \"%s\" let the edit run", input[i]);
        }
        after = NULL;
        g_assert_true(g_file_get_contents(path, &after, &alen, NULL));
        if (alen != orig_len || memcmp(after, orig_bytes, alen) != 0)
            FAIL("(e) the sweep file was rewritten");
        g_free(after);
    }

    /* ---- (f) a command that refuses to run says why, once ---- */
    {
        static const struct { const char *fer, *why; } refused[] = {
            { "threshold DBZ on NOPE below 0.3", "NOPE not found" },
            { "header-value nonsense is 3", "is not a header value" },
            { "header-value scan-mode is XYZ", "is not a valid scan-mode" },
        };
        int i;
        for (i = 0; i < (int)G_N_ELEMENTS(refused); i++) {
            gchar *m;
            g_free(collect_messages());
            do_it(refused[i].fer, "");
            test_app_runner_pump(5);
            m = collect_messages();
            if (count_substr(m, refused[i].why) != 1)
                FAIL("(f) \"%s\": expected one message \"%s\", got: %s",
                     refused[i].fer, refused[i].why, m);
            g_free(m);
            if (seds->modified && !seds->punt)
                FAIL("(f) \"%s\" let the edit run", refused[i].fer);
        }
        after = NULL;
        g_assert_true(g_file_get_contents(path, &after, &alen, NULL));
        if (alen != orig_len || memcmp(after, orig_bytes, alen) != 0)
            FAIL("(f) the sweep file was rewritten");
        g_free(after);
        /* a mode by name gets past the parser */
        g_free(collect_messages());
        do_it("header-value scan-mode is RHI", "");
        test_app_runner_pump(5);
        {
            gchar *m = collect_messages();
            if (strstr(m, "is not a"))
                FAIL("(f) scan-mode RHI: %s", m);
            g_free(m);
        }
    }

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
