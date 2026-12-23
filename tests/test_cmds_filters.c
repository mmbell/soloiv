/* test_cmds_filters.c
 *
 * Editor command audit: despeckle, flag-freckles, flag-glitches, remove-ring
 * and fix-vortex-velocities, driven through the text command path on a real
 * ray.  The expected gates are written out from the help text (see each
 * section), in physical units.  Every case runs with a field whose scale and
 * bias make a raw-count comparison go wrong if the bias is mishandled.
 *
 * Every failure is reported; the test fails once at the end.
 *
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "radar_io.h"
#include "solo_editor_structs.h"
#include "ui.h"
#include "test_app_runner.h"
#include "edit_cmd_helpers.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define CF2_DIR  "airborne/cf2/"
#define CF2_FILE "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"
#define WIN 4

extern GString *gs_complaints;

static int n_fail;
static struct dd_general_info *dgi;
static int ng;

#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

/* scale / bias pairs every filter is run with */
static const struct { float scale, bias; } packs[] = {
    { 100.f, 0.f }, { 50.f, 1000.f }, { 10.f, -300.f }
};

/* A run that must stop with a message for the user instead of editing. */
static void expect_refusal(const char *what, const char *fer)
{
    struct solo_edit_stuff *seds = return_sed_stuff();

    if (!edcmd_run(EDCMD_FER, fer))
        FAIL("%s: \"%s\" was not accepted", what, fer);
    if (!seds->punt)
        FAIL("%s: the edit was not stopped", what);
    if (!gs_complaints->len)
        FAIL("%s: no message for the user", what);
    seds->punt = NO;
}

static void run(const char *what, const char *once, const char *fer)
{
    if (once && !edcmd_run(EDCMD_ONCE, once))
        FAIL("%s: one-time \"%s\" rejected", what, once);
    if (!edcmd_run(EDCMD_FER, fer))
        FAIL("%s: \"%s\" rejected", what, fer);
    if (return_sed_stuff()->punt)
        FAIL("%s: punted: %s", what, gs_complaints->str);
}

/* ---- despeckle ----------------------------------------------------------
 * "defines a speckle [as] <integer> or less gates surrounded by delete
 * flags": '#' is a good gate, '.' a deleted one; bnd marks the gates inside
 * the boundary (NULL = no boundary).  Whether a run is a speckle is a
 * property of the data; only gates inside the boundary may change. */

static const struct {
    const char *name, *once, *data, *bnd, *want;
} speckles[] = {
 { "default 3", NULL,
   "..#..##..###..####..", NULL,
   "..............####.." },
 { "a-speckle 1", "a-speckle is 1",
   "..#..##..#..", NULL,
   ".....##....." },
 { "a-speckle 0 removes nothing", "a-speckle is 0",
   "..#..##..#..", NULL,
   "..#..##..#.." },
 { "run at both ends of the pattern", NULL,
   "##..####..##", NULL,
   "....####...." },
 { "single bad gate between long runs", NULL,
   "####.####.#.####", NULL,
   "####.####...####" },
 { "outside the boundary", NULL,
   "..##.....##....", "       xxxxxxxx",
   "..##..........." },
 { "speckle ending on the last gate of the boundary", NULL,
   "...##......", "xxxxx      ",
   "..........." },
 { "speckle starting on the first gate of the boundary", NULL,
   "...##......", "   xxxxxxxx",
   "..........." },
 { "boundary starting in a long run", NULL,
   "..########...", "        xxxxx",
   "..########..." },
 { "boundary ending in a long run", NULL,
   "..########...", "xxxx         ",
   "..########..." },
};

static void test_despeckle(void)
{
    guint i, p, at_end;
    int g;

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
      for (at_end = 0; at_end < 2; at_end++)
        for (i = 0; i < G_N_ELEMENTS(speckles); i++) {
            const char *d = speckles[i].data, *b = speckles[i].bnd;
            const char *w = speckles[i].want;
            int n = strlen(d), off = at_end ? ng - n : 0;
            char what[128];

            g_assert_cmpint(strlen(w), ==, n);
            g_snprintf(what, sizeof(what), "despeckle, %s (%s of the ray, "
                       "bias %g)", speckles[i].name, at_end ? "end" : "start",
                       packs[p].bias);
            edcmd_reset_seds(WIN);
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            for (g = 0; g < n; g++)
                if (d[g] == '#') edcmd_set(dgi, "TV", off + g, g - 7.);
            if (b) {
                g_assert_cmpint(strlen(b), ==, n);
                edcmd_set_boundary(1, 0);       /* empty */
                for (g = 0; g < n; g++)
                    return_sed_stuff()->boundary_mask_array[off + g]
                        = b[g] == 'x';
            }
            run(what, speckles[i].once, "despeckle in TV");
            for (g = 0; g < n; g++)
                n_fail += edcmd_expect(dgi, what, "TV", off + g,
                                       w[g] == '#' ? g - 7. : NAN);
        }

    /* more good gates than fit nowhere: a full ray is not a speckle */
    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "TV", 100, 0);
    edcmd_fill(dgi, "TV", 1);
    run("despeckle, full ray", NULL, "despeckle in TV");
    n_fail += edcmd_expect(dgi, "despeckle, full ray", "TV", 0, 1);
    n_fail += edcmd_expect(dgi, "despeckle, full ray", "TV", ng - 1, 1);

    edcmd_reset_seds(WIN);
    expect_refusal("despeckle, no such field", "despeckle in NOPE");
}

/* ---- flag-freckles / flag-glitches --------------------------------------
 * Background 10 with spikes.  "Set a flag if the difference between point and
 * the running average is greater than the max shear": a spike of 20 is far
 * above the threshold of 5; the background next to one spike differs from its
 * 5-gate average by at most 4 and must not be flagged; a 4 m/s bump is below
 * the threshold.  Flags are looked at by assert-bad-flags in a second field
 * as well, and the tested field itself must not change. */

typedef struct {
    const char *name, *once, *cmd;
    int b1, b2;                 /* boundary, or -1 */
    int spikes[8];              /* gates; negative list end -1 */
    int bads[12];
    int flagged[8];
    double amp;
} FlagRow;

static FlagRow flag_rows[] = {
 { "freckles: +20", NULL, "flag-freckles", -1, 0,
   { 0, 50, 90, -1 }, { -1 }, { 0, 50, 90, -1 }, 20 },
 { "freckles: -20", NULL, "flag-freckles", -1, 0,
   { 0, 50, 90, -1 }, { -1 }, { 0, 50, 90, -1 }, -20 },
 { "freckles: last gate", NULL, "flag-freckles", -1, 0,
   { -2, -1 }, { -1 }, { -2, -1 }, 20 },
 { "freckles: below the threshold", NULL, "flag-freckles", -1, 0,
   { 0, 50, 90, -1 }, { -1 }, { -1 }, 4 },
 { "freckles: threshold 25", "freckle-threshold is 25", "flag-freckles", -1, 0,
   { 0, 50, 90, -1 }, { -1 }, { -1 }, 20 },
 { "freckles: threshold 0.5 (a fraction)", "freckle-threshold is 0.5",
   "flag-freckles", -1, 0, { 50, -1 }, { -1 }, { 50, -1 }, 1 },
 { "freckles: bad neighbours", NULL, "flag-freckles", -1, 0,
   { 50, -1 }, { 1, 2, 47, 49, 51, 52, 60, -1 }, { 50, -1 }, 20 },
 { "freckles: boundary", NULL, "flag-freckles", 30, 60,
   { 5, 29, 30, 45, 60, 61, -1 }, { -1 }, { 30, 45, 60, -1 }, 20 },
 { "freckles: average of 9", "freckle-average is 9 gates", "flag-freckles",
   -1, 0, { 0, 50, 90, -1 }, { -1 }, { 0, 50, 90, -1 }, 20 },
 { "freckles: average of 5 after 9", NULL, "flag-freckles",
   -1, 0, { 0, 50, 90, -1 }, { -1 }, { 0, 50, 90, -1 }, 20 },
 { "freckles: average of 1", "freckle-average is 1 gates\n"
   "freckle-threshold is 25", "flag-freckles",
   -1, 0, { 50, -1 }, { -1 }, { -1 }, 20 },

 { "glitches: +20", "deglitch-threshold is 5", "flag-glitches", -1, 0,
   { 20, 50, 90, -1 }, { -1 }, { 20, 50, 90, -1 }, 20 },
 { "glitches: -20", "deglitch-threshold is 5", "flag-glitches", -1, 0,
   { 20, 50, 90, -1 }, { -1 }, { 20, 50, 90, -1 }, -20 },
 { "glitches: below the threshold", "deglitch-threshold is 5",
   "flag-glitches", -1, 0, { 20, 50, -1 }, { -1 }, { -1 }, 4 },
 /* a 7-gate window with 6 good gates: tested with min-gates 6, not with 7 */
 { "glitches: help example", "deglitch-radius is 3 gates\n"
   "deglitch-threshold is 15\ndeglitch-min-gates is 6", "flag-glitches", -1, 0,
   { 50, -1 }, { 52, -1 }, { 50, -1 }, 20 },
 { "glitches: too few good gates", "deglitch-threshold is 5",
   "flag-glitches", -1, 0, { 50, -1 }, { 52, -1 }, { -1 }, 20 },
 { "glitches: boundary", "deglitch-threshold is 5", "flag-glitches", 30, 60,
   { 20, 45, 70, -1 }, { -1 }, { 45, -1 }, 20 },
 /* gate 0's window has 4 good gates (0-3) */
 { "glitches: first gate", "deglitch-threshold is 5\ndeglitch-min-gates is 4",
   "flag-glitches", -1, 0, { 0, -1 }, { -1 }, { 0, -1 }, 20 },
 /* one good gate alone has no average to compare with */
 { "glitches: min-gates 1, isolated gate",
   "deglitch-threshold is 5\ndeglitch-min-gates is 1",
   "flag-glitches", -1, 0, { 50, -1 },
   { 46, 47, 48, 49, 51, 52, 53, 54, -1 }, { -1 }, 20 },
};

static int in_list(const int *l, int g)
{
    for (; *l != -1; l++)
        if ((*l == -2 ? ng - 1 : *l) == g) return 1;
    return 0;
}

static void test_flags(void)
{
    guint i, p;
    int g;

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
        for (i = 0; i < G_N_ELEMENTS(flag_rows); i++) {
            const FlagRow *r = &flag_rows[i];
            char what[128], fer[128];

            g_snprintf(what, sizeof(what), "%s (scale %g, bias %g)", r->name,
                       packs[p].scale, packs[p].bias);
            g_snprintf(fer, sizeof(fer), "clear-bad-flags\n%s in TV\n"
                       "assert-bad-flags in OT", r->cmd);
            edcmd_reset_seds(WIN);
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            edcmd_make_field(dgi, "OT", 100, 0);
            edcmd_fill(dgi, "OT", 1);
            for (g = 0; g < ng; g++)
                edcmd_set(dgi, "TV", g, in_list(r->bads, g) ? NAN
                          : in_list(r->spikes, g) ? 10 + r->amp : 10);
            if (r->b1 >= 0) edcmd_set_boundary(r->b1, r->b2);
            run(what, r->once, fer);
            for (g = 0; g < ng; g++) {
                n_fail += edcmd_expect(dgi, what, "OT", g,
                                       in_list(r->flagged, g) ? NAN : 1);
                n_fail += edcmd_expect(dgi, what, "TV", g,
                                       in_list(r->bads, g) ? NAN
                                       : in_list(r->spikes, g) ? 10 + r->amp
                                       : 10);
            }
        }

    edcmd_reset_seds(WIN);
    expect_refusal("flag-freckles, no such field", "flag-freckles in NOPE");
    edcmd_reset_seds(WIN);
    expect_refusal("flag-glitches, no such field", "flag-glitches in NOPE");
}

/* Settings are kept from one "OK Do It" to the next; what flag-glitches
 * itself falls back on must not become a setting.  The default minimum is
 * the whole window (7 gates for radius 3, 11 for radius 5).  Two gates near
 * the spike are bad, so an 11-gate window holds 9: not tested. */
static void test_glitch_stale(const char *first, const char *what)
{
    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "TV", 100, 0);
    edcmd_fill(dgi, "TV", 10);
    run(what, first, "flag-glitches in TV");

    edcmd_fill(dgi, "TV", 10);
    edcmd_set(dgi, "TV", 50, 30);
    edcmd_set(dgi, "TV", 48, NAN);
    edcmd_set(dgi, "TV", 53, NAN);
    run(what, "deglitch-radius is 5 gates", "clear-bad-flags\n"
        "flag-glitches in TV\nassert-bad-flags in TV");
    n_fail += edcmd_expect(dgi, what, "TV", 50, 30);
}

/* ---- remove-ring --------------------------------------------------------
 * "Inserts a bad data flag between the two indicated ranges."  Limits are
 * given in gates (converted to km from the file's ranges); half values fall
 * between two gates. */

static void test_ring(void)
{
    const double r0 = dgi->dds->celvc->dist_cells[0];
    const double gs = dgi->dds->celvc->dist_cells[1] - r0;
    const int last = ng - 1;
    struct { const char *name; double from, to; int b1, b2, w1, w2; } rows[] = {
        { "ring in the middle", 19.6, 30.4, -1, 0, 20, 30 },
        { "one gate", 19.6, 20.4, -1, 0, 20, 20 },
        { "first gates", -0.4, 3.4, -1, 0, 0, 3 },
        { "to the end", last - 4.4, last + 0.4, -1, 0, last - 4, last },
        { "from inside to far beyond the ray", last - 4.4, last + 200.4, -1, 0,
          last - 4, last },
        { "from inside to 1e9 km", last - 4.4, 1.e12 / gs, -1, 0,
          last - 4, last },
        { "all beyond the end of the ray", last + 20.4, last + 40.4, -1, 0,
          -1, -2 },
        { "across the boundary", 19.6, 30.4, 25, 60, 25, 30 },
        { "outside the boundary", 19.6, 30.4, 40, 60, -1, -2 },
    };
    guint i;
    int g;

    for (i = 0; i < G_N_ELEMENTS(rows); i++) {
        char what[80], fer[128];

        g_snprintf(what, sizeof(what), "remove-ring, %s", rows[i].name);
        g_snprintf(fer, sizeof(fer), "remove-ring in TV from %.5f to %.5f km.",
                   (r0 + rows[i].from * gs) * .001,
                   (r0 + rows[i].to * gs) * .001);
        edcmd_reset_seds(WIN);
        edcmd_make_field(dgi, "TV", 50, 1000);
        edcmd_fill(dgi, "TV", -3);
        edcmd_set(dgi, "TV", 22, NAN);
        if (rows[i].b1 >= 0) edcmd_set_boundary(rows[i].b1, rows[i].b2);
        run(what, NULL, fer);
        for (g = 0; g < ng; g++)
            n_fail += edcmd_expect(dgi, what, "TV", g, g == 22
                                   || (g >= rows[i].w1 && g <= rows[i].w2)
                                   ? NAN : -3);
    }
    if (r0 > gs) {      /* a ring in front of the first gate */
        char fer[128];
        g_snprintf(fer, sizeof(fer), "remove-ring in TV from 0 to %.5f km.",
                   (r0 - .8 * gs) * .001);
        edcmd_reset_seds(WIN);
        edcmd_fill(dgi, "TV", -3);
        run("remove-ring before the first gate", NULL, fer);
        n_fail += edcmd_expect(dgi, "remove-ring before the first gate", "TV",
                               0, -3);
    }
    edcmd_reset_seds(WIN);
    expect_refusal("remove-ring, no such field",
                   "remove-ring in NOPE from 1 to 2 km.");
}

/* ---- fix-vortex-velocities ----------------------------------------------
 * Dual PRT, 5:4 (ELDORA): VS is measured at the higher PRF, VL at the lower.
 * A true velocity V is seen as V folded into +-nyqS and +-nyqL,
 * nyq = wavelength * PRF / 4, and the two together give V back within
 * +-5 nyqL (= 4 nyqS). */

#define FREQ_GHZ 9.35
#define PRT_S 0.5       /* ms: 2000 Hz */
#define PRT_L 0.625     /* ms: 1600 Hz */

static double fold(double v, double nyq)
{
    return v - 2 * nyq * floor((v + nyq) / (2 * nyq));
}

static void vortex_radar(double prt_s, double prt_l, double ghz)
{
    struct radar_d *radd = dgi->dds->radd;
    struct parameter_d *s = dgi->dds->parm[dd_find_field(dgi, "VS")];
    struct parameter_d *l = dgi->dds->parm[dd_find_field(dgi, "VL")];

    radd->num_freq_trans = ghz > 0 ? 1 : 0;
    radd->freq1 = ghz;
    radd->num_ipps_trans = prt_s > 0 ? 2 : 0;
    radd->interpulse_per1 = prt_s;
    radd->interpulse_per2 = prt_l;
    s->xmitted_freq = l->xmitted_freq = ghz > 0 ? 1 : 0;
    s->interpulse_time = prt_s > 0 ? 1 : 0;
    l->interpulse_time = prt_l > 0 ? 2 : 0;
}

static void vortex_fields(int p, int mixed)
{
    edcmd_make_field(dgi, "VS", packs[p].scale, packs[p].bias);
    edcmd_make_field(dgi, "VL", mixed ? 200 : packs[p].scale,
                     mixed ? 77 : packs[p].bias);
    edcmd_make_field(dgi, "VR", mixed ? 40 : packs[p].scale,
                     mixed ? -500 : packs[p].bias);
}

static void test_vortex(void)
{
    const double lambda = 2.997925e8 / (FREQ_GHZ * 1e9);
    const double nyqS = lambda * 2000 / 4, nyqL = lambda * 1600 / 4;
    int p, mixed, g, bnd;

    for (p = 0; p < (int)G_N_ELEMENTS(packs); p++)
      for (mixed = 0; mixed < 2; mixed++)
        for (bnd = 0; bnd < 2; bnd++) {
            char what[128];
            double tol;

            g_snprintf(what, sizeof(what), "fix-vortex-velocities (bias %g%s%s)",
                       packs[p].bias, mixed ? ", three packings" : "",
                       bnd ? ", boundary" : "");
            edcmd_reset_seds(WIN);
            vortex_fields(p, mixed);
            vortex_radar(PRT_S, PRT_L, FREQ_GHZ);
            for (g = 0; g < ng; g++) {
                double v = -60.3 + 120.6 * g / (ng - 1);
                edcmd_set(dgi, "VS", g, fold(v, nyqS));
                edcmd_set(dgi, "VL", g, fold(v, nyqL));
                edcmd_set(dgi, "VR", g, 1.);
            }
            edcmd_set(dgi, "VS", 10, NAN);              /* nothing to use */
            edcmd_set(dgi, "VL", 12, NAN);
            edcmd_set(dgi, "VS", 14, 30);               /* noise: they can */
            edcmd_set(dgi, "VL", 14, -30);              /* never differ by 60 */
            edcmd_set(dgi, "VS", 16, -30);
            edcmd_set(dgi, "VL", 16, 30);
            if (bnd) edcmd_set_boundary(5, 150);
            run(what, NULL, "fix-vortex-velocities in VR");
            /* each of the three stored values is rounded */
            tol = edcmd_tol(dgi, "VR") + (edcmd_tol(dgi, "VS")
                                          + edcmd_tol(dgi, "VL")) / 2;
            for (g = 0; g < ng; g++) {
                double v = -60.3 + 120.6 * g / (ng - 1);
                double got = edcmd_get(dgi, "VR", g);
                int bad = g == 10 || g == 12 || g == 14 || g == 16;

                if (bnd && (g < 5 || g > 150))
                    n_fail += edcmd_expect(dgi, what, "VR", g, 1.);
                else if (bad)
                    n_fail += edcmd_expect(dgi, what, "VR", g, NAN);
                else if (isnan(got) || fabs(got - v) > tol)
                    FAIL("%s: VR gate %d is %g, expected %g", what, g, got, v);
            }
        }

    /* what the CfRadial reader leaves: no PRTs, no frequency */
    {
        const struct { const char *name; double s, l, f; } none[] = {
            { "no PRTs or frequency", 0, 0, 0 },
            { "no PRTs", 0, 0, FREQ_GHZ },
            { "no frequency", PRT_S, PRT_L, 0 },
            { "equal PRTs", PRT_S, PRT_S, FREQ_GHZ },
            { "PRTs swapped", PRT_L, PRT_S, FREQ_GHZ },
            /* the table of folds only covers 5:4 */
            { "10:9 PRT ratio", 0.5, 0.5 * 10 / 9, FREQ_GHZ },
            { "3:2 PRT ratio", 0.5, 0.75, FREQ_GHZ },
        };
        guint i;
        for (i = 0; i < G_N_ELEMENTS(none); i++) {
            char what[80];
            g_snprintf(what, sizeof(what), "fix-vortex-velocities, %s",
                       none[i].name);
            edcmd_reset_seds(WIN);
            vortex_fields(0, 0);
            vortex_radar(none[i].s, none[i].l, none[i].f);
            edcmd_fill(dgi, "VS", 3);
            edcmd_fill(dgi, "VL", 3);
            edcmd_fill(dgi, "VR", 1);
            expect_refusal(what, "fix-vortex-velocities in VR");
            n_fail += edcmd_expect(dgi, what, "VR", 20, 1);
        }
    }
    edcmd_reset_seds(WIN);
    expect_refusal("fix-vortex-velocities, no such field",
                   "fix-vortex-velocities in NOPE");
}

static void vortex_without(const char *have)
{
    char what[80];

    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, NULL);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "VR", 100, 0);
    edcmd_make_field(dgi, have, 100, 0);
    g_snprintf(what, sizeof(what), "fix-vortex-velocities with only %s", have);
    expect_refusal(what, "fix-vortex-velocities in VR");
    if (!strstr(gs_complaints->str, *have == 'V' && have[1] == 'S'
                ? "VL" : "VS"))
        FAIL("%s: the message does not name the missing field: %s", what,
             gs_complaints->str);
}

/* ---- driver ------------------------------------------------------------- */

static void filters_action(GtkWidget *main_window, gpointer user_data)
{
    int nrays;

    (void)main_window;
    (void)user_data;
    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, &nrays);
    g_assert_cmpint(nrays, >, 0);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    ng = edcmd_ngates(dgi);
    g_assert_cmpint(ng, >, 160);

    test_despeckle();
    test_flags();
    test_glitch_stale("deglitch-threshold is 5",
                      "deglitch-min-gates not set, radius 3 then 5");
    test_glitch_stale("deglitch-threshold is 5\ndeglitch-min-gates is 100",
                      "deglitch-min-gates 100, radius 3 then 5");
    test_ring();
    test_vortex();
    vortex_without("VS");
    vortex_without("VL");

    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "TV", 100, 0);
    edcmd_fill(dgi, "TV", 10);
    g_assert_true(edcmd_run(EDCMD_ONCE, "freckle-average is 0 gates"));
    expect_refusal("freckle-average 0", "flag-freckles in TV");
    edcmd_reset_seds(WIN);
    g_assert_true(edcmd_run(EDCMD_ONCE, "freckle-average is -2 gates"));
    expect_refusal("freckle-average -2", "flag-freckles in TV");

    if (n_fail)
        g_error("%d filter command failures (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.cmdsfilters",
                               filters_action, NULL);
}
