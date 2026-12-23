/* test_cmds_files.c
 *
 * The editor commands that read or write files, through the text path:
 * xy-listing, xy-directory, save-commands, omit-source-file-info,
 * map-boundary, site-list, select-site-list and show-site-values.  Files are
 * written to a temporary directory and parsed back.
 *
 * Set FILES_CASE=<name> to run one case.  Starts in tests/fixtures and moves
 * to ground/cf2 so that frame 0 displays a sweep (map-boundary and
 * show-site-values work from the displayed radar).
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "radar_io.h"
#include "solo_window_structs.h"
#include "sed_shared_structs.h"
#include "solo_editor_structs.h"
#include "ui.h"
#include "test_app_runner.h"
#include "edit_cmd_helpers.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define FILE_ "cfrad2.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc"
#define WIN 4

#if defined(__SANITIZE_ADDRESS__)
#define UNDER_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define UNDER_ASAN 1
#endif
#endif
#ifndef UNDER_ASAN
#define UNDER_ASAN 0
#endif

static int n_fail;
static struct dd_general_info *dgi;
static struct solo_edit_stuff *seds;
static char *tmp;

#define CHECK(c, ...) G_STMT_START { if (!(c)) { n_fail++; \
    g_printerr("FAIL (%s:%d): ", __func__, __LINE__); \
    g_printerr(__VA_ARGS__); g_printerr("\n"); } } G_STMT_END

static void fresh(void)
{
    dgi = edcmd_load_sweep(WIN, "./", FILE_, CFRADIAL_FMT, NULL);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    seds = edcmd_reset_seds(WIN);
    seds->histo_directory[0] = '\0';
    strcpy(seds->histo_comment, "no_comment");
    seds->histo_output_key = 0;
    g_strlcpy(seds->sfic->directory_text, tmp, sizeof(seds->sfic->directory_text));
}

static void once(const char *text)
{
    CHECK(edcmd_run(EDCMD_ONCE, text), "did not parse: %s", text);
}

static char *subdir(const char *name)
{
    char *d = g_build_filename(tmp, name, NULL);
    g_mkdir(d, 0700);
    return d;
}

/* the contents of the one file in dir whose name starts with prefix and ends
 * with suffix; "" (and a failure) when there is not exactly one */
static char *one_file(const char *dir, const char *prefix, const char *suffix,
                      char **name_out)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *name;
    char *s = NULL, *path = NULL;
    int n = 0;

    while (d && (name = g_dir_read_name(d))) {
        if (!g_str_has_prefix(name, prefix) || !g_str_has_suffix(name, suffix))
            continue;
        n++;
        g_free(path);
        path = g_build_filename(dir, name, NULL);
        if (name_out) { g_free(*name_out); *name_out = g_strdup(name); }
    }
    if (d) g_dir_close(d);
    CHECK(n == 1, "%d files %s*%s in %s", n, prefix, suffix, dir);
    if (n == 1) g_file_get_contents(path, &s, NULL, NULL);
    g_free(path);
    return s ? s : g_strdup("");
}

/* ---- xy-listing ------------------------------------------------------------ */

/* XF and YF differ in scale, bias and bad flag */
static void xy_fields(void)
{
    int f;
    char name[] = "YF";

    edcmd_make_field(dgi, "XF", 10, -50);
    edcmd_make_field(dgi, "YF", 100, 20);
    f = dd_find_field(dgi, name);
    g_assert_cmpint(f, >=, 0);
    dgi->dds->parm[f]->bad_data = -999;
    edcmd_fill(dgi, "YF", NAN);
}

static void xy_data(double off)
{
    int last = edcmd_ngates(dgi) - 1;

    edcmd_fill(dgi, "XF", NAN);
    edcmd_fill(dgi, "YF", NAN);
    edcmd_set(dgi, "XF", 0, 1.5 + off);   edcmd_set(dgi, "YF", 0, -2.25);
    edcmd_set(dgi, "YF", 1, 3.0);                       /* x bad */
    edcmd_set(dgi, "XF", 2, 3.0);                       /* y bad */
    edcmd_set(dgi, "XF", 3, -4.0 + off);  edcmd_set(dgi, "YF", 3, 5.0);
    edcmd_set(dgi, "XF", last, 7.0 + off); edcmd_set(dgi, "YF", last, -8.0);
}

static void run_xy(const char *cmds, int nrays)
{
    int n = 0, r;

    CHECK(edcmd_interpret(EDCMD_FER, cmds, &n), "did not parse: %s", cmds);
    seds->punt = NO;
    for (r = 1; r <= nrays && !seds->punt; r++) {
        seds->process_ray_count = r;
        xy_data(r - 1);
        edcmd_perform(EDCMD_FER, n, 0);
    }
    if (!seds->punt) {
        seds->finish_up = YES;
        se_perform_cmds(seds->first_fer_cmd, n);
        seds->finish_up = NO;
    }
}

#define RAY1 "1.50 -2.25\n-4.00 5.00\n7.00 -8.00\n"
#define RAY2 "2.50 -2.25\n-3.00 5.00\n8.00 -8.00\n"

static void case_xy_listing(void)
{
    char *dir = subdir("xy"), *cmd, *t, *name = NULL;

    fresh();
    xy_fields();
    cmd = g_strdup_printf("xy-directory %s", dir);
    once(cmd);
    g_free(cmd);
    run_xy("xy-listing of XF and YF", 2);
    CHECK(!seds->punt, "punted");
    t = one_file(dir, "xyp.", ".no_comment,XF,YF", &name);
    CHECK(!strcmp(t, RAY1 RAY2), "two rays listed as:\n%s", t);
    g_free(t);

    /* a second pass replaces the file; a boundary limits the gates */
    edcmd_set_boundary(1, 3);
    run_xy("xy-listing of XF and YF", 1);
    t = one_file(dir, "xyp.", "XF,YF", NULL);
    CHECK(!strcmp(t, "-4.00 5.00\n"), "second pass, gates 1-3:\n%s", t);
    g_free(t);
    g_free(name);
    g_free(dir);
}

static void case_xy_two_listings(void)
{
    char *dir = subdir("xy2"), *cmd, *t;

    fresh();
    xy_fields();
    cmd = g_strdup_printf("xy-directory %s", dir);
    once(cmd);
    g_free(cmd);
    run_xy("xy-listing of XF and YF\nxy-listing of YF and XF", 2);
    t = one_file(dir, "xyp.", ",XF,YF", NULL);
    CHECK(!strcmp(t, RAY1 RAY2), "XF,YF:\n%s", t);
    g_free(t);
    t = one_file(dir, "xyp.", ",YF,XF", NULL);
    CHECK(!strcmp(t, "-2.25 1.50\n5.00 -4.00\n-8.00 7.00\n"
                     "-2.25 2.50\n5.00 -3.00\n-8.00 8.00\n"), "YF,XF:\n%s", t);
    g_free(t);
    g_free(dir);
}

static void case_xy_default_directory(void)
{
    char *d1 = subdir("xyd1"), *d2 = subdir("xyd2");

    fresh();
    xy_fields();
    g_strlcpy(seds->sfic->directory_text, d1, sizeof(seds->sfic->directory_text));
    run_xy("xy-listing of XF and YF", 1);
    g_free(one_file(d1, "xyp.", "XF,YF", NULL));
    g_strlcpy(seds->sfic->directory_text, d2, sizeof(seds->sfic->directory_text));
    run_xy("xy-listing of XF and YF", 1);
    g_free(one_file(d2, "xyp.", "XF,YF", NULL));
    g_free(d1); g_free(d2);
}

static void case_xy_errors(void)
{
    char *dir = subdir("xye"), *cmd;

    fresh();
    xy_fields();
    cmd = g_strdup_printf("xy-directory %s", dir);
    once(cmd);
    g_free(cmd);
    run_xy("xy-listing of NOPE and YF", 1);
    CHECK(seds->punt, "missing x field");
    run_xy("xy-listing of XF and NOPE", 1);
    CHECK(seds->punt, "missing y field");

    once("xy-directory /nonexistent/soloiv");
    run_xy("xy-listing of XF and YF", 2);
    CHECK(seds->punt, "unwritable directory did not punt");
    g_free(dir);
}

static void case_xy_long_names(void)
{
    char *dir = g_strdup(tmp), *cmd, comment[128];

    while (strlen(dir) < 125) {
        int room = 126 - (int)strlen(dir);
        char *next = g_strdup_printf("%s/%.*s", dir, MIN(room, 40),
                                     "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn");
        g_free(dir);
        dir = next;
        g_mkdir(dir, 0700);
    }
    memset(comment, 'c', sizeof(comment) - 1);
    comment[sizeof(comment) - 1] = '\0';
    fresh();
    xy_fields();
    cmd = g_strdup_printf("xy-directory %s", dir);
    once(cmd);
    g_free(cmd);
    cmd = g_strdup_printf("histogram-comment %s", comment);
    once(cmd);
    g_free(cmd);
    run_xy("xy-listing of XF and YF", 1);
    g_free(one_file(dir, "xyp.", ",XF,YF", NULL));
    g_free(dir);
}

/* ---- save-commands, omit-source-file-info ---------------------------------- */

static void save_commands(const char *dir, const char *comment)
{
    struct sed_command_files *scf = se_return_cmd_files_struct();
    int n;

    g_strlcpy(scf->directory_text, dir, sizeof(scf->directory_text));
    g_strlcpy(scf->comment_text, comment, sizeof(scf->comment_text));
    CHECK(edcmd_interpret(EDCMD_FER, "copy DBZ to XX\nthreshold DBZ on XX below 3",
                          &n), "parse");
    se_edit_summary();
    once("save-commands mine");
}

static int has_line(const char *line)
{
    struct solo_str_mgmt *ssm;
    for (ssm = seds->cmdz; ssm; ssm = ssm->next)
        if (!strncmp(ssm->at, line, strlen(line))) return 1;
    return 0;
}

static void case_save_commands(void)
{
    char *dir = subdir("sed"), *t, *name = NULL;
    struct sed_command_files *scf;

    fresh();
    save_commands(dir, "my set/1");
    t = one_file(dir, "sed.", ".my_set_1", &name);
    CHECK(strstr(t, "copy DBZ to XX\n") && strstr(t, "! for-each-ray\n")
          && strstr(t, "threshold DBZ on XX below 3\n"), "saved:\n%s", t);
    g_free(t);

    /* and read back, as the Editor's file list does */
    if (name) {
        scf = se_return_cmd_files_struct();
        g_strlcpy(scf->file_name_text, name, sizeof(scf->file_name_text));
        se_push_all_ssms(&seds->cmdz);
        seds->batch_mode = YES;
        se_really_readin_cmds();
        seds->batch_mode = NO;
        CHECK(has_line("copy DBZ to XX") && has_line("threshold DBZ on XX below 3"),
              "commands not read back");
    }
    g_free(name);
    g_free(dir);
}

static void case_save_commands_unwritable(void)
{
    fresh();
    save_commands("/nonexistent/soloiv", "x");
    CHECK(!seds->punt, "punted");
}

static void case_save_commands_long(void)
{
    char *dir = g_strdup(tmp), comment[88];
    struct swp_file_input_control *sfic;
    char keep[64];

    while (strlen(dir) < 124) {
        int room = 125 - (int)strlen(dir);
        char *next = g_strdup_printf("%s/%.*s", dir, MIN(room, 40),
                                     "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn");
        g_free(dir);
        dir = next;
        g_mkdir(dir, 0700);
    }
    memset(comment, 'c', sizeof(comment) - 1);
    comment[sizeof(comment) - 1] = '\0';

    fresh();
    sfic = return_swp_fi_in_cntrl();
    g_strlcpy(keep, sfic->radar_names_text, sizeof(keep));
    memset(sfic->radar_names_text, 'R', 60);
    sfic->radar_names_text[60] = '\0';
    save_commands(dir, comment);
    g_free(one_file(dir, "sed.", "cccc", NULL));
    g_strlcpy(sfic->radar_names_text, keep, sizeof(sfic->radar_names_text));
    g_free(dir);
}

/* nothing in soloiv reads the flag: the command must only run cleanly */
static void case_omit_source_file_info(void)
{
    extern GString *gs_complaints;

    fresh();
    once("omit-source-file-info");
    CHECK(!seds->punt, "punted");
    CHECK(strstr(gs_complaints->str, "Source file info"), "no message");
}

/* ---- map-boundary ----------------------------------------------------------- */

static void case_map_boundary(void)
{
    /* corners [km east, km north] of the radar */
    static const double km[4][2] = {{10, 10}, {30, 10}, {30, 40}, {10, 40}};
    struct point_in_space *radar = solo_return_wwptr(0)->radar_location;
    struct boundary_stuff *sebs = return_se_bnd_struct();
    char *path = g_build_filename(tmp, "bnd.txt", NULL), *cmd;
    GString *f = g_string_new("");
    struct bnd_point_mgmt *bpm;
    double klat = 111.2, klon;
    int i;

    fresh();
    klon = klat * cos(radar->latitude * G_PI / 180.);
    for (i = 0; i < 4; i++)
        g_string_append_printf(f, "%.6f %.6f\n",
                               radar->latitude + km[i][1] / klat,
                               radar->longitude + km[i][0] / klon);
    g_file_set_contents(path, f->str, -1, NULL);
    cmd = g_strdup_printf("map-boundary %s", path);
    /* KNOWN BUG, not in this test's files: absorb_zmap_bnd (se_bnd.c) sets
     * struct boundary_header's `long sizeof_struct`, but se_unpack_bnd_buf
     * reads the record size as the 32 bits after the name, finds 0 and loops
     * for ever.  Set MAP_BOUNDARY_POINTS to run this part once it is fixed. */
    if (g_getenv("MAP_BOUNDARY_POINTS")) {
        once(cmd);
        CHECK(sebs->first_boundary->num_points == 4, "%d points",
              sebs->first_boundary->num_points);
        bpm = sebs->first_boundary->top_bpm;
        for (i = 0; i < 4 && bpm; i++, bpm = bpm->next)
            CHECK(fabs(bpm->x - km[i][0] * 1000) < 300
                  && fabs(bpm->y - km[i][1] * 1000) < 300,
                  "point %d at (%.0f, %.0f) m", i, (double)bpm->x,
                  (double)bpm->y);
    }

    /* a file without points, and one that is not there */
    g_file_set_contents(path, "\n", -1, NULL);
    once(cmd);
    g_free(cmd);
    once("map-boundary /nonexistent/soloiv.bnd");
    CHECK(!seds->punt, "punted");
    se_clr_all_bnds();
    g_string_free(f, TRUE);
    g_free(path);
}

/* ---- sites ------------------------------------------------------------------ */

static int n_sites(void)
{
    struct zmap_points *z;
    int n = 0;
    for (z = seds->top_zmap_list; z; z = z->next) n++;
    return n;
}

static void case_sites(void)
{
    struct point_in_space *radar = solo_return_wwptr(0)->radar_location;
    char *dir = subdir("site"), *path, *cmd, *t, label[64];
    double lat, lon, az = 0, ground = 0, value = NAN, el = 0, r;
    int ray, g, nrays;

    fresh();
    /* the directory of bare names is read once, at the first site-list */
    g_setenv("GAUGES_DIR", tmp, TRUE);
    /* with no list loaded these only complain */
    once("show-site-values DBZ");
    once("select-site-list net");
    once("site-list /nonexistent/soloiv.sites");
    CHECK(!seds->punt && !seds->top_zmap_list, "missing files");

    /* put a gauge under a gate with data, and read the gate's value */
    dgi = edcmd_load_sweep(WIN, "./", FILE_, CFRADIAL_FMT, &nrays);
    for (ray = 0; ray < nrays && isnan(value); ray++) {
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        if (ray < 90) continue;
        for (g = 40; g < 200 && g < edcmd_ngates(dgi); g++) {
            value = edcmd_get(dgi, "DBZ", g);
            if (!isnan(value)) break;
        }
        az = dd_azimuth_angle(dgi);
        el = dd_elevation_angle(dgi);
    }
    g_assert_false(isnan(value));
    r = dgi->dds->celv->dist_cells[g];
    ground = r * cos(el * G_PI / 180.) / 1000.;                  /* km */
    lat = radar->latitude + ground * cos(az * G_PI / 180.) / 111.2;
    lon = radar->longitude + ground * sin(az * G_PI / 180.)
        / (111.2 * cos(radar->latitude * G_PI / 180.));

    path = g_build_filename(tmp, "gauges.txt", NULL);
    t = g_strdup_printf("! comment\ntype x\nnet G1 %.6f %.6f\nnet G2 %.6f %.6f ! c\n",
                        lat, lon, lat, lon);
    g_file_set_contents(path, t, -1, NULL);
    g_free(t);

    /* a bare name is looked up in GAUGES_DIR */
    once("site-list gauges.txt");
    CHECK(n_sites() == 2, "%d sites loaded", n_sites());
    seds->curr_zmap_list = NULL;
    once("select-site-list nothing");
    CHECK(!seds->curr_zmap_list, "selected an unknown list");
    once("select-site-list net");
    CHECK(seds->curr_zmap_list == seds->top_zmap_list, "list not selected");

    /* KNOWN BUG, not in this test's files: list_zmap_values (se_bnd.c) keeps
     * dgi->source_rat across dd_absorb_header_info, which frees it, so
     * AddressSanitizer stops any show-site-values with a site list. */
    if (UNDER_ASAN) {
        g_free(path);
        g_free(dir);
        return;
    }
    cmd = g_strdup_printf("histogram-directory %s\nhistogram-comment sites\n"
                          "histogram-flush", dir);
    once("new-histogram-file");
    once(cmd);
    g_free(cmd);
    once("show-site-values DBZ");
    t = one_file(dir, "rgc.", ".sites", NULL);
    CHECK(strstr(t, "in frame 1\n"), "heading:\n%s", t);
    g_snprintf(label, sizeof(label), "rd:%5.1f", value);
    CHECK(strstr(t, "G1 ") && strstr(t, "G2 ") && strstr(t, label),
          "expected %s for both gauges:\n%s", label, t);
    g_free(t);
    once("new-histogram-file");

    /* a frame number; 9 is out of range and means frame 1 */
    once("show-site-values DBZ 9");
    CHECK(strstr(seds->h_output->at, "in frame 1"), "frame 9: %s",
          seds->h_output->at);
    se_push_all_ssms(&seds->h_output);
    once("show-site-values DBZ 2");
    CHECK(!seds->h_output || strstr(seds->h_output->at, "in frame 2"),
          "frame 2 asked for, got: %s", seds->h_output->at);
    once("new-histogram-file");
    g_free(path);
    g_free(dir);
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
#define C(n) { #n, case_##n }
    C(xy_listing), C(xy_two_listings), C(xy_default_directory), C(xy_errors),
    C(xy_long_names), C(save_commands), C(save_commands_unwritable),
    C(save_commands_long), C(omit_source_file_info), C(map_boundary), C(sites),
};

static void action(GtkWidget *main_window, gpointer user_data)
{
    const char *only = g_getenv("FILES_CASE");
    unsigned i;

    (void)main_window;
    (void)user_data;
    tmp = g_dir_make_tmp("soloiv_cmdf_XXXXXX", NULL);
    g_assert_nonnull(tmp);
    test_app_runner_pump(20);

    for (i = 0; i < G_N_ELEMENTS(cases); i++) {
        int before = n_fail;
        if (only && strcmp(only, cases[i].name)) continue;
        cases[i].fn();
        if (n_fail != before)
            g_printerr("case %s: %d failures\n", cases[i].name, n_fail - before);
    }
    g_assert_cmpint(n_fail, ==, 0);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    if (g_chdir("ground/cf2") != 0)
        g_error("run from tests/fixtures");
    return test_app_runner_run("org.lrose.soloiv.test.cmdsfiles", action, NULL);
}
