/* test_cmds_histogram.c
 *
 * Every histogram command of the editor through the text path, on synthetic
 * gate data put into a real PPI sweep.  Oracles are hand-counted bins and,
 * for areas, the annular sector between neighbouring gate ranges over the
 * azimuth interval the ray covers.  All files go to a temporary directory.
 *
 * Set HISTO_CASE=<name> to run one case.  cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "radar_io.h"
#include "solo_editor_structs.h"
#include "sed_shared_structs.h"
#include "ui.h"
#include "test_app_runner.h"
#include "edit_cmd_helpers.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define DIR_  "ground/cf2/"
#define FILE_ "cfrad2.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc"
#define WIN 4
#define NAZ 5

static int n_fail;
static struct dd_general_info *dgi;
static struct solo_edit_stuff *seds;
static char *tmp;
static double az[NAZ];

#define CHECK(c, ...) G_STMT_START { if (!(c)) { n_fail++; \
    g_printerr("FAIL (%s:%d): ", __func__, __LINE__); \
    g_printerr(__VA_ARGS__); g_printerr("\n"); } } G_STMT_END

/* ---- driving ------------------------------------------------------------ */

/* a fresh sweep and editor, histogram settings at their startup values */
static void fresh(void)
{
    dgi = edcmd_load_sweep(WIN, DIR_, FILE_, CFRADIAL_FMT, NULL);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    seds = edcmd_reset_seds(WIN);
    seds->histo_directory[0] = '\0';
    strcpy(seds->histo_comment, "no_comment");
    seds->histo_key = 0;
    seds->histo_output_key = 0;
    seds->histo_flush = NO;
    seds->histo_low = seds->histo_high = seds->histo_increment = 0;
    seds->histogram_field[0] = '\0';
    seds->h_pairs = NULL;
    se_push_all_ssms(&seds->h_output);
    g_strlcpy(seds->sfic->directory_text, tmp, sizeof(seds->sfic->directory_text));
}

static void once(const char *text)
{
    CHECK(edcmd_run(EDCMD_ONCE, text), "did not parse: %s", text);
}

/* "do-histogram" over nrays rays of the loaded sweep, then the final pass.
 * The data of field TST is put in by fill() for each ray. */
static void run_rays(int nrays, void (*fill)(void))
{
    int n = 0, r;

    CHECK(edcmd_interpret(EDCMD_FER, "do-histogram", &n), "do-histogram");
    seds->punt = NO;
    seds->finish_up = NO;
    for (r = 1; r <= nrays && !seds->punt; r++) {
        seds->process_ray_count = seds->sweep_ray_count = r;
        if (fill) fill();
        edcmd_perform(EDCMD_FER, n, 0);
        if (r < nrays && !seds->punt) edcmd_next_ray(dgi);
    }
    if (!seds->punt) {
        seds->finish_up = YES;
        se_perform_cmds(seds->first_fer_cmd, n);
        seds->finish_up = NO;
    }
}

/* ---- reading results ----------------------------------------------------- */

static char *output_text(void)
{
    GString *g = g_string_new("");
    struct solo_str_mgmt *ssm;

    for (ssm = seds->h_output; ssm; ssm = ssm->next)
        g_string_append(g, ssm->at);
    return g_string_free(g, FALSE);
}

/* the number following label in text, or NAN */
static double after(const char *text, const char *label)
{
    const char *p = strstr(text, label);
    return p ? g_ascii_strtod(p + strlen(label), NULL) : NAN;
}

static void expect_text(const char *what, const char *text, const char *label,
                        double want, double tol)
{
    double got = after(text, label);
    CHECK(fabs(got - want) <= tol, "%s: '%s' is %g, expected %g",
          what, label, got, want);
}

static int count_of(const char *s, const char *sub)
{
    int n = 0;
    for (s = strstr(s, sub); s; s = strstr(s + 1, sub)) n++;
    return n;
}

static void expect_bins(const char *what, const int *want, int nb, int times)
{
    int i;
    CHECK(seds->histo_num_bins == nb, "%s: %d bins, expected %d",
          what, seds->histo_num_bins, nb);
    for (i = 0; i < nb && i < seds->histo_num_bins; i++)
        CHECK(seds->counts_array[i] == want[i] * times,
              "%s: bin %d holds %d, expected %d", what, i,
              seds->counts_array[i], want[i] * times);
}

/* files in dir whose name starts with prefix; returns the number, *path the
 * first one found whose name ends with suffix */
static int find_files(const char *dir, const char *prefix, const char *suffix,
                      char **path)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *name;
    int n = 0;

    if (path) *path = NULL;
    if (!d) return 0;
    while ((name = g_dir_read_name(d))) {
        if (!g_str_has_prefix(name, prefix)) continue;
        n++;
        if (path && !*path && g_str_has_suffix(name, suffix))
            *path = g_build_filename(dir, name, NULL);
    }
    g_dir_close(d);
    return n;
}

static char *slurp(const char *path)
{
    char *s = NULL;
    if (!path || !g_file_get_contents(path, &s, NULL, NULL)) return g_strdup("");
    return s;
}

/* ---- data ----------------------------------------------------------------- */

typedef struct { int gate; double v; } Gv;
static const Gv *cur_gv;
static int cur_ngv;

static void put_gv(void)
{
    int i, g;
    edcmd_fill(dgi, "TST", NAN);
    for (i = 0; i < cur_ngv; i++) {
        g = cur_gv[i].gate < 0 ? edcmd_ngates(dgi) - 1 : cur_gv[i].gate;
        edcmd_set(dgi, "TST", g, cur_gv[i].v);
    }
}

static void data(float scale, float bias, const Gv *gv, int ngv)
{
    edcmd_make_field(dgi, "TST", scale, bias);
    cur_gv = gv;
    cur_ngv = ngv;
}
#define DATA(scale, bias, gv) data(scale, bias, gv, G_N_ELEMENTS(gv))

/* edges of [-2,3) in bins of 1: below {-30,-2.1}, bins {-2,-1.1} {-1}
 * {0,0.9} {1} {2.9}, above {3,7}; first and last gate used */
static const Gv basic_gv[] = {
    {0, -2.0}, {1, -1.1}, {2, -1.0}, {3, 0.0}, {4, 0.9}, {5, 1.0}, {6, 2.9},
    {7, 3.0}, {8, -2.1}, {9, 7.0}, {-1, -30.0}
};
static const int basic_bins[] = {2, 1, 2, 1, 1};
#define BASIC_SETUP \
    "count-histogram on TST\nregular-histogram-parameters low -2 high 3 increment 1"

/* ---- counts ---------------------------------------------------------------- */

static void case_counts(void)
{
    char *t;
    int nrays = 3, ng;

    fresh();
    DATA(10, -50, basic_gv);
    ng = edcmd_ngates(dgi);
    once(BASIC_SETUP);
    run_rays(nrays, put_gv);
    CHECK(!seds->punt, "punted");
    expect_bins("counts", basic_bins, 5, nrays);
    t = output_text();
    CHECK(strstr(t, "Counts Histogram in regular intervals of TST"), "title: %s", t);
    expect_text("counts", t, "Missing:", nrays * (ng - 11), 0);
    expect_text("counts", t, "Points below:", nrays * 2, 0);
    expect_text("counts", t, "Points above:", nrays * 2, 0);
    expect_text("counts", t, "Points between:", nrays * 7, 0);
    /* sum 0.7 and sum of squares 16.43 per ray */
    expect_text("counts", t, "Mean:", 0.1, .006);
    expect_text("counts", t, "Sdev:", sqrt((3 * 16.43 - 21 * .01) / 20), .006);
    /* 6 of 21 in bin 0, 9 to bin 1, 15 to bin 2: the 11th is in bin 2 */
    expect_text("counts", t, "Median:", 0.5, .006);
    expect_text("counts", t, "Mode:", -1.5, .006);
    g_free(t);
}

static void case_median_odd(void)
{
    static const Gv gv[] = {{10, 0.5}, {11, 5.5}, {12, 9.5}};
    char *t;

    fresh();
    DATA(100, 0, gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 10 increment 1");
    run_rays(1, put_gv);
    t = output_text();
    expect_text("median of three", t, "Median:", 5.5, .006);
    g_free(t);
}

static void case_partial_last_bin(void)
{
    static const Gv gv[] = {{10, 1}, {11, 4}, {12, 9.5}, {13, 10}};
    static const int want[] = {1, 1, 0, 1};

    fresh();
    DATA(10, 7, gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 10 increment 3");
    run_rays(1, put_gv);
    expect_bins("low 0 high 10 by 3", want, 4, 1);
}

/* an increment finer than the stored quantum allows as a whole count */
static void case_fine_increment(void)
{
    static const Gv gv[] = {{10, .1}, {11, .2}, {12, .3}, {13, .4}, {14, .5},
                            {15, .7}, {16, .8}};
    static const int want[] = {2, 2, 2, 1};

    fresh();
    DATA(10, 0, gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 1 increment 0.25");
    run_rays(1, put_gv);
    expect_bins("increment 0.25 at scale 10", want, 4, 1);
}

static void case_tenth_edges(void)
{
    static const Gv gv[] = {{10, 0}, {11, .3}, {12, .6}, {13, .7}, {14, .99}};
    static const int want[] = {1, 0, 0, 1, 0, 0, 1, 1, 0, 1};

    fresh();
    DATA(100, -3, gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 1 increment 0.1");
    run_rays(1, put_gv);
    expect_bins("increment 0.1 edges", want, 10, 1);
}

static void case_constant(void)
{
    char *t;

    fresh();
    edcmd_make_field(dgi, "TST", 100, 0);
    edcmd_fill(dgi, "TST", 3.3);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 10 increment 1");
    run_rays(1, NULL);
    t = output_text();
    expect_text("constant", t, "Mean:", 3.3, .006);
    expect_text("constant", t, "Sdev:", 0, .006);
    g_free(t);
}

/* a field the file does not have starts every ray as all bad flags */
static void put_boundary(void)
{
    edcmd_fill(dgi, "TST", 1.5);
}

static void case_boundary(void)
{
    static const int want[] = {0, 5};
    char *t;

    fresh();
    edcmd_make_field(dgi, "TST", 10, 0);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 2 increment 1");
    edcmd_set_boundary(5, 9);
    seds->num_segments = 1;
    run_rays(2, put_boundary);
    expect_bins("boundary", want, 2, 2);
    t = output_text();
    expect_text("boundary", t, "Missing:", 0, 0);
    g_free(t);

    /* a boundary no ray crosses: nothing to report, not the run before */
    se_push_all_ssms(&seds->h_output);
    seds->boundary_exists = seds->use_boundary = YES;
    seds->num_segments = 0;
    run_rays(2, put_boundary);
    CHECK(!seds->h_output, "boundary missing every ray printed an old histogram");
    seds->num_segments = 0;
    seds->boundary_exists = seds->use_boundary = NO;
}

/* ---- irregular bins --------------------------------------------------------- */

static void case_irregular(void)
{
    /* overall -40..80, stored in whole units: gaps and both edges */
    static const Gv gv[] = {{0, -39}, {1, -20}, {2, 0}, {3, 20}, {4, 30},
                            {5, 79}, {6, -41}, {-1, 80}};
    struct se_pairs *p;
    char *t;

    fresh();
    DATA(1, 0, gv);
    once("count-histogram on TST\n"
         "irregular-histogram-bin from -40 to -10\n"
         "irregular-histogram-bin from 10 to 80");
    run_rays(2, put_gv);
    CHECK(!seds->punt, "punted");
    p = seds->h_pairs;
    CHECK(p && p->next && !p->next->next, "expected two irregular bins");
    if (p && p->next) {
        CHECK(p->sum == 4, "bin -40..-10 holds %d, expected 4", (int)p->sum);
        CHECK(p->next->sum == 6, "bin 10..80 holds %d, expected 6",
              (int)p->next->sum);
    }
    t = output_text();
    CHECK(strstr(t, "irregular intervals of TST"), "title");
    expect_text("irregular", t, "Points below:", 2, 0);
    expect_text("irregular", t, "Points above:", 2, 0);
    expect_text("irregular", t, "Points between:", 12, 0);
    expect_text("irregular", t, "Mode:", 45, .006);
    g_free(t);

    /* count-histogram starts over: the irregular bins are forgotten */
    once(BASIC_SETUP);
    CHECK(!seds->h_pairs, "count-histogram kept the irregular bins");
    run_rays(1, put_gv);
    t = output_text();
    CHECK(strstr(t, "regular intervals of TST") && !strstr(t, "irregular"),
          "second run still irregular");
    g_free(t);
}

/* sums beyond the range of an int */
static void case_big_sums(void)
{
    struct se_pairs *p;
    char *t;
    int i;

    fresh();
    DATA(10, 0, basic_gv);
    once("count-histogram on TST\n"
         "irregular-histogram-bin from 0 to 4\nirregular-histogram-bin from 4 to 10");
    run_rays(1, put_gv);        /* sets up the 100 bins of 0.1 */
    for (i = 0; i < seds->histo_num_bins; i++) seds->counts_array[i] = 0;
    for (i = 0; i < 4; i++) seds->counts_array[i] = 1000000000;
    p = seds->h_pairs;
    seds->medium_count = 100;
    se_push_all_ssms(&seds->h_output);
    se_histo_fin_irreg_counts();
    CHECK(p->sum > 3999999999.0, "pair sum %.0f, expected 4e9", (double)p->sum);
    t = output_text();
    expect_text("big sums", t, "Mode:", 2, .006);
    g_free(t);

    fresh();
    DATA(10, 0, basic_gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 3 increment 1");
    run_rays(1, put_gv);
    seds->counts_array[0] = seds->counts_array[1] = 1500000000;
    seds->counts_array[2] = 1600000000;
    seds->medium_count = 1500000000;
    seds->medium_count *= 2;
    seds->medium_count += 1600000000;
    se_push_all_ssms(&seds->h_output);
    se_histo_fin_counts();
    t = output_text();
    expect_text("big sums", t, "Points between:", 4600000000.0, 0);
    expect_text("big sums", t, "Median:", 1.5, .006);
    g_free(t);
}

/* ---- areas ------------------------------------------------------------------ */

static double angle_between(double a, double b)
{
    return fabs(remainder(b - a, 360.0));
}

static void case_areas(void)
{
    static Gv gv[18];
    double a0 = 0, a1 = 0, alow = 0, ahigh = 0, rad, sector, r1, r2, d;
    char *t;
    int i, k, n = 0, nrays = 3;

    for (i = 10; i < 20; i++) gv[n++] = (Gv){i, 1.0};
    for (i = 20; i < 25; i++) gv[n++] = (Gv){i, 7.0};
    gv[n++] = (Gv){30, -3};
    gv[n++] = (Gv){31, 12};
    gv[n++] = (Gv){32, 10};     /* at "high": above */

    fresh();
    data(10, -50, gv, n);
    for (k = 0; k < nrays; k++) {
        /* the first ray covers the step to the second, later ones half the
         * step between their neighbours */
        sector = k == 0 ? angle_between(az[0], az[1])
                        : .5 * angle_between(az[k - 1], az[k + 1]);
        rad = sector * G_PI / 180.;
        for (i = 0; i < n; i++) {
            r1 = dgi->dds->celv->dist_cells[gv[i].gate - 1];
            r2 = dgi->dds->celv->dist_cells[gv[i].gate];
            d = .5 * rad * (r2 * r2 - r1 * r1);
            if (gv[i].v == 1.0) a0 += d;
            else if (gv[i].v == 7.0) a1 += d;
            else if (gv[i].v < 0) alow += d;
            else ahigh += d;
        }
    }
    once("area-histogram on TST\nregular-histogram-parameters low 0 high 10 increment 5");
    run_rays(nrays, put_gv);
    CHECK(!seds->punt, "punted");
    CHECK(fabs(seds->areas_array[0] - a0) < 1e-3 * a0, "bin 0 area %g, expected %g",
          seds->areas_array[0], a0);
    CHECK(fabs(seds->areas_array[1] - a1) < 1e-3 * a1, "bin 1 area %g, expected %g",
          seds->areas_array[1], a1);
    t = output_text();
    CHECK(strstr(t, "Areas Histogram in regular intervals of TST"), "title");
    expect_text("areas", t, "Points between:", 15 * nrays, 0);
    expect_text("areas", t, "Low area:", alow * 1e-6, .06);
    expect_text("areas", t, "High area:", ahigh * 1e-6, .06);
    expect_text("areas", t, "Histogram area:", (a0 + a1) * 1e-6, .06);
    expect_text("areas", t, "Mean:", 3.0, .06);
    g_free(t);

    /* irregular bins over areas */
    once("area-histogram on TST\n"
         "irregular-histogram-bin from 0 to 5\nirregular-histogram-bin from 5 to 10");
    run_rays(nrays, put_gv);
    t = output_text();
    expect_text("irregular areas", t, "Histogram area:", (a0 + a1) * 1e-6, .06);
    g_free(t);
}

/* counts and then areas with the same number of bins */
static void case_counts_then_areas(void)
{
    fresh();
    DATA(10, 0, basic_gv);
    once("count-histogram on TST\nregular-histogram-parameters low 0 high 37 increment 1");
    run_rays(1, put_gv);
    once("area-histogram on TST");
    run_rays(1, put_gv);
    CHECK(!seds->punt && seds->areas_array, "area histogram after counts");
}

/* ---- setup that cannot make bins -------------------------------------------- */

static void refused(const char *what, const char *setup)
{
    fresh();
    DATA(10, 0, basic_gv);
    once(setup);
    run_rays(2, put_gv);
    CHECK(seds->punt, "%s: was not refused", what);
}

static void case_no_field(void)
{
    fresh();
    run_rays(2, NULL);
    CHECK(seds->punt, "do-histogram before any setup did not punt");
    refused("missing field", "count-histogram on NOPE\n"
            "regular-histogram-parameters low 0 high 1 increment 1");
}
static void case_no_params(void)
{
    refused("no parameters", "count-histogram on TST");
}
static void case_zero_increment(void)
{
    refused("zero increment", "count-histogram on TST\n"
            "regular-histogram-parameters low 0 high 1 increment 0");
}
static void case_negative_increment(void)
{
    refused("negative increment", "area-histogram on TST\n"
            "regular-histogram-parameters low 0 high 10 increment -1");
}
static void case_high_below_low(void)
{
    refused("high < low", "count-histogram on TST\n"
            "regular-histogram-parameters low 5 high -5 increment 1");
}
static void case_empty_irregular(void)
{
    refused("empty irregular range", "count-histogram on TST\n"
            "irregular-histogram-bin from 3 to 3");
}

static void case_long_field(void)
{
    char *s = g_strdup_printf("count-histogram on %0100d\n"
        "regular-histogram-parameters low 0 high 1 increment 1", 7);
    refused("long field name", s);
    g_free(s);
}

/* ---- files ------------------------------------------------------------------- */

static void case_file_append_new(void)
{
    char *dir = g_build_filename(tmp, "f", NULL), *cmd, *path, *t, *t2;
    int nl;

    g_mkdir(dir, 0700);
    fresh();
    DATA(10, -50, basic_gv);
    once("new-histogram-file");
    CHECK(!seds->punt, "new-histogram-file punted");
    cmd = g_strdup_printf("histogram-directory %s\n"
                          "histogram-comment \"my run/1\"\nhistogram-flush\n"
                          BASIC_SETUP, dir);
    once(cmd);
    g_free(cmd);
    run_rays(2, put_gv);
    CHECK(find_files(dir, "hgm.", ".my_run_1", &path) == 1, "hgm file missing");
    t = slurp(path);            /* flushed: readable while still open */
    t2 = output_text();
    CHECK(!strcmp(t, t2), "file differs from the histogram:\n%s", t);
    expect_text("file", t, "Points between:", 14, 0);
    g_free(t); g_free(t2);

    /* the second run is appended */
    once(BASIC_SETUP);
    run_rays(1, put_gv);
    t = slurp(path);
    CHECK(count_of(t, "Counts Histogram") == 2, "second run not appended");
    nl = strlen(t);
    g_free(t);

    once("dont-append-histogram-to-file\n" BASIC_SETUP);
    run_rays(1, put_gv);
    t = slurp(path);
    CHECK((int)strlen(t) == nl, "dont-append-histogram-to-file still wrote");
    g_free(t);

    once("append-histogram-to-file\n" BASIC_SETUP);
    run_rays(1, put_gv);
    t = slurp(path);
    CHECK(count_of(t, "Counts Histogram") == 3, "append did not resume");
    g_free(t);
    g_free(path);

    once("histogram-comment second\nnew-histogram-file\n" BASIC_SETUP);
    run_rays(1, put_gv);
    CHECK(find_files(dir, "hgm.", ".second", &path) == 2, "no second file");
    t = slurp(path);
    CHECK(count_of(t, "Counts Histogram") == 1, "new file holds %d histograms",
          count_of(t, "Counts Histogram"));
    g_free(t);
    g_free(path);
    g_free(dir);
    once("new-histogram-file");
}

/* with no histogram-directory the file goes beside the data being edited */
static void case_default_directory(void)
{
    char *d1 = g_build_filename(tmp, "d1", NULL);
    char *d2 = g_build_filename(tmp, "d2", NULL);
    char *dirs[2];
    int i;

    dirs[0] = d1; dirs[1] = d2;
    fresh();
    DATA(10, 0, basic_gv);
    for (i = 0; i < 2; i++) {
        g_mkdir(dirs[i], 0700);
        g_strlcpy(seds->sfic->directory_text, dirs[i],
                  sizeof(seds->sfic->directory_text));
        once("new-histogram-file\n" BASIC_SETUP);
        run_rays(1, put_gv);
        CHECK(find_files(dirs[i], "hgm.", "", NULL) == 1,
              "run %d: no histogram beside its data", i + 1);
    }
    once("new-histogram-file");
    g_free(d1); g_free(d2);
}

static void case_unwritable(void)
{
    char *t;

    fresh();
    DATA(10, 0, basic_gv);
    once("new-histogram-file\nhistogram-directory /nonexistent/soloiv\n" BASIC_SETUP);
    run_rays(1, put_gv);
    t = output_text();
    CHECK(strstr(t, "Counts Histogram"), "no histogram");
    g_free(t);
    once("new-histogram-file");
}

/* the longest directory and comment a command line can carry */
static void case_long_names(void)
{
    char *dir = g_strdup(tmp), *cmd, *path;
    char comment[128];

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
    DATA(10, 0, basic_gv);
    once("new-histogram-file");
    cmd = g_strdup_printf("histogram-directory %s", dir);
    once(cmd);
    g_free(cmd);
    cmd = g_strdup_printf("histogram-comment %s", comment);
    once(cmd);
    g_free(cmd);
    once(BASIC_SETUP);
    run_rays(1, put_gv);
    CHECK(find_files(dir, "hgm.", "cccc", &path) == 1, "no file for long names");
    g_free(path);
    g_free(dir);
    once("new-histogram-file");
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
#define C(n) { #n, case_##n }
    C(counts), C(median_odd), C(partial_last_bin), C(fine_increment),
    C(tenth_edges), C(constant), C(boundary), C(irregular), C(big_sums),
    C(areas), C(counts_then_areas), C(no_field), C(no_params),
    C(zero_increment), C(negative_increment), C(high_below_low),
    C(empty_irregular), C(long_field), C(file_append_new),
    C(default_directory), C(unwritable), C(long_names),
};

static void action(GtkWidget *main_window, gpointer user_data)
{
    const char *only = g_getenv("HISTO_CASE");
    unsigned i;
    int k;

    (void)main_window;
    (void)user_data;
    tmp = g_dir_make_tmp("soloiv_hgm_XXXXXX", NULL);
    g_assert_nonnull(tmp);

    dgi = edcmd_load_sweep(WIN, DIR_, FILE_, CFRADIAL_FMT, NULL);
    for (k = 0; k < NAZ; k++) {
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        az[k] = dd_azimuth_angle(dgi);
    }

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
    return test_app_runner_run("org.lrose.soloiv.test.cmdshistogram",
                               action, NULL);
}
