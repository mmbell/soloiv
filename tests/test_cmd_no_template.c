/* test_cmd_no_template.c
 *
 * Issue #25: some registered editor keywords have no command template
 * (omit-source-file-info, site-list, radar-names, version, ...).  ok_cmd
 * leaves the parsed command's tmplt NULL for them, and sii_cmd_tmplt_tokens
 * dereferences it (se_proc_data.c), so merely typing one into a command box
 * crashed the program.
 *
 * Interpreting such a command must not crash: it may be accepted or
 * rejected, but the process has to survive.  Each keyword is interpreted in a
 * forked child so a crash is reported per keyword instead of killing the
 * test.  The three named in the issue are always tried; so is every other
 * registered keyword that has no template (found by looking the keyword up in
 * the template list the same way ok_cmd does).
 *
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "solo_editor_structs.h"
#include "ui.h"
#include "test_app_runner.h"
#include "edit_cmd_helpers.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define WIN 4

static int has_template(struct solo_edit_stuff *seds, const char *kw)
{
    struct solo_list_mgmt *slm = seds->all_templates;
    int ii, nk = strlen(kw);

    for (ii = 0; ii < slm->num_entries; ii++) {
        char *aa = solo_list_entry(slm, ii);
        if (strlen(aa) && strncmp(aa, kw, nk) == 0) return 1;
    }
    return 0;
}

/* Interpret `text` in a child; returns 0 if it survived, else the signal. */
static int survives(const char *text)
{
    pid_t pid;
    int status = 0, n;

    fflush(NULL);
    pid = fork();
    g_assert_cmpint(pid, >=, 0);
    if (pid == 0) {
        alarm(20);
        edcmd_reset_seds(WIN);
        edcmd_interpret(EDCMD_ONCE, text, &n);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status)) return WTERMSIG(status);
    return 0;
}

static void no_template_action(GtkWidget *main_window, gpointer user_data)
{
    struct solo_edit_stuff *seds;
    struct ui_cmd_mgmt *ucm;
    GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
    int nfail = 0, i;
    static const char *named[] = {
        "omit-source-file-info", "radar-names N42RF-TM", "version last",
    };

    (void)main_window;
    (void)user_data;

    edcmd_load_sweep(WIN, "airborne/cf2/",
                     "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc",
                     CFRADIAL_FMT, NULL);
    edcmd_next_ray(dd_window_dgi(WIN));
    seds = edcmd_reset_seds(WIN);

    for (i = 0; i < (int)G_N_ELEMENTS(named); i++)
        g_ptr_array_add(texts, g_strdup(named[i]));
    for (ucm = seds->all_cmds; ucm; ucm = ucm->next) {
        if (!ucm->keyword || has_template(seds, ucm->keyword)) continue;
        /* skip the ones already listed (by their leading keyword) */
        for (i = 0; i < (int)G_N_ELEMENTS(named); i++)
            if (!strncmp(named[i], ucm->keyword, strlen(ucm->keyword)))
                break;
        if (i < (int)G_N_ELEMENTS(named)) continue;
        g_ptr_array_add(texts, g_strdup(ucm->keyword));
    }

    for (i = 0; i < (int)texts->len; i++) {
        const char *t = g_ptr_array_index(texts, i);
        int sig = survives(t);
        g_printerr("[no_template] \"%s\": %s\n", t,
                   sig ? "CRASHED" : "ok");
        if (sig) {
            nfail++;
            g_printerr("FAIL: interpreting \"%s\" killed the process "
                       "(signal %d)\n", t, sig);
        }
    }
    g_ptr_array_free(texts, TRUE);
    if (nfail)
        g_error("%d keywords without a template crashed the interpreter",
                nfail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.cmdnotemplate",
                               no_template_action, NULL);
}
