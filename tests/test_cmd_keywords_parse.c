/* test_cmd_keywords_parse.c
 *
 * The editor's command table, end to end through the parser:
 *
 *   1. keywords are unique, and the shortest unambiguous prefix (at least 4
 *      characters: "and" and "or" are noise words) of each resolves to that keyword;
 *   2. every command has a template, and a line built from the template with
 *      sample arguments parses;
 *   3. every template the user can pick from the command lists belongs to a
 *      registered command;
 *   4. every concrete example in the help text parses as printed.
 *
 * Parse failures pop up a message (sii_message), which is harmless here.
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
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

#pragma GCC diagnostic ignored "-Wunused-variable"
#include "help_edit.h"

#define WIN 4
static int n_fail;
#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

static struct ui_cmd_mgmt *find_cmd(const char *kw)
{
    struct ui_cmd_mgmt *u = return_sed_stuff()->all_cmds;
    for (; u; u = u->next)
        if (!strcmp(u->keyword, kw)) return u;
    return NULL;
}

/* Parse one line; returns the keyword it resolved to, or NULL. */
static const char *parse(const char *line)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    int n = 0;

    se_push_all_ssms(&seds->fer_cmds);
    if (!edcmd_interpret(EDCMD_FER, line, &n) || n != 1) return NULL;
    return seds->first_fer_cmd->keyword;
}

/* Replace each <type> of a template with a sample argument. */
static char *sample(const char *tmplt)
{
    GString *s = g_string_new("");
    const char *p = tmplt, *q;

    while (*p) {
        if (*p != '<' || !(q = strchr(p, '>'))) {
            g_string_append_c(s, *p++);
            continue;
        }
        if (g_str_has_prefix(p, "<field>")) g_string_append(s, "VEL");
        else if (g_str_has_prefix(p, "<integer>")) g_string_append(s, "4");
        else if (g_str_has_prefix(p, "<value>")) g_string_append(s, "-1.5");
        else if (g_str_has_prefix(p, "<real>")) g_string_append(s, "-1.5");
        else if (g_str_has_prefix(p, "<where>")) g_string_append(s, "above");
        else g_string_append(s, "word");
        p = q + 1;
    }
    return g_string_free(s, FALSE);
}

static void check_table(void)
{
    struct ui_cmd_mgmt *all = return_sed_stuff()->all_cmds, *u, *v;
    int n = 0;

    for (u = all; u; u = u->next, n++) {
        size_t len = strlen(u->keyword), k;
        const char *got;
        char *line, *args;

        for (v = u->next; v; v = v->next)
            if (!strcmp(u->keyword, v->keyword))
                FAIL("%s is registered twice", u->keyword);

        /* the shortest prefix no other keyword shares (possibly all of it) */
        for (k = 4; k < len; k++) {
            for (v = all; v; v = v->next)
                if (v != u && !strncmp(u->keyword, v->keyword, k)) break;
            if (!v) break;
        }
        parse(u->keyword);      /* looks the template up */
        if (!return_sed_stuff()->first_fer_cmd->tmplt) {
            FAIL("%s has no template", u->keyword);
            continue;
        }
        args = sample(return_sed_stuff()->first_fer_cmd->tmplt + len);
        line = g_strdup_printf("%.*s%s", (int)k, u->keyword, args);
        got = parse(line);
        if (!got || strcmp(got, u->keyword))
            FAIL("\"%s\" gave %s, expected %s", line, got ? got : "an error",
                 u->keyword);
        g_free(line);
        g_free(args);
    }
    g_assert_cmpint(n, >, 80);
}

static void check_templates(struct solo_list_mgmt *slm, const char *which)
{
    int i;
    for (i = 0; i < slm->num_entries; i++) {
        char *kw = g_strdup(solo_list_entry(slm, i));
        kw[strcspn(kw, " ")] = '\0';
        if (*kw && !find_cmd(kw))
            FAIL("%s lists \"%s\", which is not a command", which, kw);
        g_free(kw);
    }
}

static void check_help(const char *name, const gchar *const *text, int n)
{
    static const char *not_commands[] = {
        "bad-flags-mask",       /* a help topic, cross-referenced */
        "inside or outside boundaries.",
    };
    int i, j;

    for (i = 0; i < n; i++) {
        const char *t = text[i];
        if (!t || !g_str_has_prefix(t, "    ") || strchr("! ", t[4])) continue;
        t += 4;
        for (j = 0; j < (int)G_N_ELEMENTS(not_commands); j++)
            if (g_str_has_prefix(t, not_commands[j])) break;
        if (j < (int)G_N_ELEMENTS(not_commands)) continue;
        if (strchr(t, '<') || !strchr(t, ' ')) {
            /* a syntax line or a bare cross-reference: check the keyword */
            char *kw = g_strdup(t);
            kw[strcspn(kw, " ")] = '\0';
            if (!find_cmd(kw))
                FAIL("help for %s names \"%s\", which is not a command",
                     name, kw);
            g_free(kw);
        }
        else if (!parse(t))
            FAIL("help for %s: the example \"%s\" does not parse", name, t);
    }
}
#define HELP(a) check_help(#a, a, G_N_ELEMENTS(a))

static void action(GtkWidget *main_window, gpointer user_data)
{
    struct solo_edit_stuff *seds;

    (void)main_window;
    (void)user_data;
    edcmd_load_sweep(WIN, "airborne/cf2/",
                     "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc",
                     CFRADIAL_FMT, NULL);
    edcmd_next_ray(dd_window_dgi(WIN));
    seds = edcmd_reset_seds(WIN);

    check_table();
    check_templates(seds->all_fer_cmds, "the for-each-ray list");
    check_templates(seds->all_other_cmds, "the one-time list");
    HELP(BB_unfolding);
    HELP(absolute_value);
    HELP(and_bad_flags);
    HELP(assert_bad_flags);
    HELP(assign_value);
    HELP(bad_flags_mask);
    HELP(clear_bad_flags);
    HELP(copy_bnd);
    HELP(copy_bad_flags);
    HELP(despeckle);
    HELP(do_histogram);
    HELP(duplicate);
    HELP(establish_and_reset);
    HELP(fix_vortex_velocities);
    HELP(flag_freckles);
    HELP(flag_glitches);
    HELP(flagged_add);
    HELP(flagged_multiply);
    HELP(forced_unfolding);
    HELP(header_value);
    HELP(ignore_field);
    HELP(merge_field);
    HELP(one_time);
    HELP(or_bad_flags);
    HELP(radial_shear);
    HELP(remove_aircraft_motion);
    HELP(remove_ring);
    HELP(remove_storm_motion);
    HELP(remove_surface);
    HELP(rewrite);
    HELP(set_bad_flags);
    HELP(threshold);
    HELP(unconditional_delete);
    HELP(xor_bad_flags);
    HELP(xy_listing);
    HELP(Bargen_Brown_ac_unfoldingz_cc);
    HELP(flag_freckles_cc);
    HELP(flag_glitches_cc);
    HELP(irregular_histogram_cc);
    HELP(radial_shear_cc);
    HELP(regular_histogram_cc);
    HELP(thresholding_cc);
    HELP(zap_test_cc);
    if (n_fail) g_error("%d failures (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.cmdkeywords", action,
                               NULL);
}
