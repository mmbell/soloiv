/* test_one_time_settings.c
 *
 * Issue #25: one-time ("settings") commands such as "a-speckle is 5" did
 * nothing, or only worked when typed in full.  They parse fine -- ok_cmd
 * accepts any unambiguous prefix of a keyword -- but the handlers dispatch on
 * the text the user typed (strncmp(uc_text, "a-speckle", 7), ...), so an
 * abbreviation silently matched no branch.  A few handlers also had typos in
 * their keyword (deglitch-min_gates).
 *
 * Table driven.  Each row names a one-time setting, a for-each-ray command
 * that is sensitive to it, synthetic gate data, and a predicate that is true
 * only when the NON-default setting took effect.  For every row:
 *
 *   1. baseline: per-ray command alone, defaults        -> predicate false
 *   2. the full keyword in the one-time list + per-ray  -> predicate true
 *   3. an abbreviation (>= 3 chars, unique among keywords) -> predicate true
 *
 * All text goes through the real parse path (text -> ssms -> ucm -> perform).
 * Every failing case is reported; the test fails at the end if there were any.
 *
 * Oracles (documented per row below) come from reading the handlers:
 * se_despeckle, se_cpy_field (shift-field), se_radial_shear, se_funfold,
 * se_threshold_field (first-good-gate), se_ac_surface_tweak, se_flag_freckles,
 * se_flag_glitches.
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
#include "nc_oracle.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define CF2_DIR  "airborne/cf2/"
#define CF2_FILE "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"
#define WIN 4

static int n_fail;
static struct dd_general_info *dgi;
static double ray_agl_m;        /* the file's AGL at the loaded ray */
static double file_vbw_deg;     /* the file's vertical beam width */
static int ngates;

#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

typedef struct {
    const char *name;
    const char *context;        /* extra one-time lines applied in every run */
    const char *once_full;      /* the setting, full keyword */
    const char *once_abbrev;    /* the setting, abbreviated keyword */
    const char *fer;            /* the sensitive for-each-ray commands */
    void (*fill)(void);         /* synthetic gate data */
    int  (*nondefault)(void);   /* true iff the non-default setting acted */
} Row;

/* ---- data helpers ------------------------------------------------------- */

static short *fld(const char *name, short *bad)
{
    short *s = edcmd_field_data(dgi, name, bad);
    g_assert_nonnull(s);
    return s;
}

static void fill_const(const char *name, double phys)
{
    short bad, *s = fld(name, &bad);
    int g;
    for (g = 0; g < ngates; g++) s[g] = edcmd_scale(dgi, name, phys);
}

static void fill_bad(const char *name)
{
    short bad, *s = fld(name, &bad);
    int g;
    for (g = 0; g < ngates; g++) s[g] = bad;
}

/* ---- rows ---------------------------------------------------------------- */

/* a-speckle: despeckle removes any run of good gates no longer than
 * a_speckle (se_despeckle: "nn > a_speckle" keeps a run).  Default 3.
 * Gates 20-23 are a run of 4 (kept by default, removed with 5); gates 50-52
 * are a run of 3 (removed either way, a sanity check on the oracle). */
static void fill_speckle(void)
{
    int g;
    short bad, *s = fld("VEL", &bad);
    fill_bad("VEL");
    for (g = 20; g <= 23; g++) s[g] = edcmd_scale(dgi, "VEL", 3.0);
    for (g = 50; g <= 52; g++) s[g] = edcmd_scale(dgi, "VEL", 3.0);
}
static int speckle_fired(void)
{
    short bad, *s = fld("VEL", &bad);
    if (s[50] != bad) FAIL("despeckle left a 3-gate run (oracle broken)");
    return s[20] == bad && s[23] == bad;
}

/* gates-shifted: shift-field moves the data outward by that many gates,
 * bad-filling the first ones: dst[i] = src[i - n].  Default 0 = a copy. */
static void fill_shift(void)
{
    int g;
    short *s = fld("DBZ", NULL);
    for (g = 0; g < ngates; g++) s[g] = (short)(1000 + g);
}
static int shift_fired(void)
{
    short bad, *d = fld("SHF", &bad), *s = fld("DBZ", NULL);
    return d[0] == bad && d[1] == bad && d[2] == bad && d[10] == s[7];
}

/* offset-for-radial-shear: dst[k] = src[k + n] - src[k].  Default n = 0 so
 * the shear is identically 0.  src[g] = 1000 + 10 g, so n = 2 gives 20. */
static void fill_shear(void)
{
    int g;
    short *s = fld("DBZ", NULL);
    for (g = 0; g < ngates; g++) s[g] = (short)(1000 + 10 * g);
}
static int shear_fired(void)
{
    short *d = fld("SHR", NULL);
    return d[10] == 20 && d[11] == 20;
}

/* nyquist-velocity: forced-unfolding around 0 folds a value v with
 * |v| > nyq by k*2*nyq, k = round(-v/(2 nyq)).  v = 15 with nyq = 10 gives
 * k = -1 (unfolds to -5, "folds by 20").  The sweep's own Nyquist velocity
 * (the default) is above 15, so the default leaves 15 alone. */
static void fill_nyq(void)
{
    fill_const("VEL", 15.0);
}
static int nyq_fired(void)
{
    short *s = fld("VEL", NULL);
    return s[10] == edcmd_scale(dgi, "VEL", -5.0);
}

/* first-good-gate: threshold marks the first n gates bad before it does
 * anything else.  The threshold itself (above 200) removes nothing. */
static void fill_fgg(void)
{
    fill_const("DBZ", 20.0);
}
static int fgg_fired(void)
{
    short bad, *s = fld("DBZ", &bad);
    int g;
    for (g = 0; g < 5; g++) if (s[g] != bad) return 0;
    return s[5] != bad;
}

/* optimal-beamwidth / surface-gate-shift: remove-surface wipes from
 * gate_of(ground range) + surface_gate_shift, the range from the closed-form
 * geometry using the beam width (file's, or the override) and the file's AGL.
 * 4 degrees moves the intersection to a nearer range than 2 does. */
static void fill_surface(void)
{
    fill_const("DBZ", 20.0);
}
static int first_bad_gate(void)
{
    short bad, *s = fld("DBZ", &bad);
    int g;
    for (g = 0; g < ngates; g++) if (s[g] == bad) return g;
    return -1;
}
static int beamwidth_fired(void)
{
    int want = edcmd_expected_surface_gate(dgi, ray_agl_m, 4.0, -3);
    int def = edcmd_expected_surface_gate(dgi, ray_agl_m, file_vbw_deg, -3);
    int got = first_bad_gate();
    if (want == def || want < 0 || def < 0)
        FAIL("optimal-beamwidth row: oracle degenerate (%d vs %d)", want, def);
    return got == want;
}
static int gateshift_fired(void)
{
    int want = edcmd_expected_surface_gate(dgi, ray_agl_m, file_vbw_deg, 0);
    int def = edcmd_expected_surface_gate(dgi, ray_agl_m, file_vbw_deg, -3);
    int got = first_bad_gate();
    if (want == def || want < 0 || def < 0)
        FAIL("surface-gate-shift row: oracle degenerate (%d vs %d)", want, def);
    return got == want;
}

/* freckles: VEL ramps 2 m/s per gate (held flat after gate 99 to stay in
 * range of a short).  flag-freckles compares each gate with a running
 * average of navg neighbours; on a ramp the average lags the gate by
 * 2*(navg+1)/2 m/s, so with the default navg = 5 the lag is 6 > the default
 * threshold 5 and gates are flagged; navg = 3 (lag 4) or threshold 10 are
 * not.  assert-bad-flags then deletes the flagged gates. */
static void fill_ramp(void)
{
    int g;
    short *s = fld("VEL", NULL);
    for (g = 0; g < ngates; g++)
        s[g] = edcmd_scale(dgi, "VEL", 2.0 * (g < 99 ? g : 99));
}
static int ramp_unflagged(void)
{
    short bad, *s = fld("VEL", &bad);
    return s[50] != bad && s[51] != bad;
}

/* deglitch-threshold: VEL is 0 except a +8 m/s spike at gate 40.
 * flag-glitches flags a gate whose value differs from the average of the
 * other gates in its window (7 wide) by more than the threshold.  The default
 * threshold is 0, so gate 37 (whose window holds the spike: diff 8/6 = 1.33)
 * is flagged; with threshold 10 nothing is (spike diff 8 < 10).  The
 * predicate is therefore "gates 37 and 40 both survive". */
static void fill_spike(void)
{
    short *s = fld("VEL", NULL);
    int g;
    for (g = 0; g < ngates; g++) s[g] = edcmd_scale(dgi, "VEL", 0.0);
    s[40] = edcmd_scale(dgi, "VEL", 8.0);
}
static int spike_kept(void)
{
    short bad, *s = fld("VEL", &bad);
    return s[37] != bad && s[40] != bad;
}

/* deglitch-min-gates (with threshold 5, so only a real spike is flagged): the
 * spike gate's window has gates 41-43 bad, so only 4 good gates.  A window is
 * only tested once it holds at least min-gates good gates; the default is the
 * whole window (7), so the spike is skipped.  With min-gates 4 the spike
 * (diff 8 > 5) is flagged. */
static void fill_spike_holes(void)
{
    short bad, *s = fld("VEL", &bad);
    int g;
    fill_spike();
    for (g = 41; g <= 43; g++) s[g] = bad;
}
static int spike_removed(void)
{
    short bad, *s = fld("VEL", &bad);
    return s[40] == bad;
}

/* deglitch-radius: two adjacent +8 spikes at gates 40, 41 and threshold 7.
 * For gate 40, the average of the other gates in the window is 8/6 = 1.33
 * (radius 3, the default) or 8/10 = 0.8 (radius 5), so the difference is
 * 6.67 (not > 7, kept) or 7.2 (> 7, flagged). */
static void fill_two_spikes(void)
{
    short *s = fld("VEL", NULL);
    int g;
    for (g = 0; g < ngates; g++) s[g] = edcmd_scale(dgi, "VEL", 0.0);
    s[40] = s[41] = edcmd_scale(dgi, "VEL", 8.0);
}

/* spikes at gates 34 and 43 (see the "3 after 5" row) */
static void fill_far_spikes(void)
{
    short *s = fld("VEL", NULL);
    int g;
    for (g = 0; g < ngates; g++) s[g] = edcmd_scale(dgi, "VEL", 0.0);
    s[34] = s[43] = edcmd_scale(dgi, "VEL", 8.0);
}
static int gate43_removed(void)
{
    short bad, *s = fld("VEL", &bad);
    return s[43] == bad;
}

#define GLITCH "flag-glitches in VEL\nassert-bad-flags in VEL"
#define FRECKLE "flag-freckles in VEL\nassert-bad-flags in VEL"

static Row rows[] = {
 { "a-speckle", NULL, "a-speckle is 5", "a-spe is 5",
   "despeckle in VEL", fill_speckle, speckle_fired },
 { "gates-shifted", NULL, "gates-shifted is 3", "gat is 3",
   "shift-field DBZ put-in SHF", fill_shift, shift_fired },
 { "offset-for-radial-shear", NULL, "offset-for-radial-shear is 2", "off is 2",
   "radial-shear in DBZ put-in SHR", fill_shear, shear_fired },
 { "nyquist-velocity", NULL, "nyquist-velocity is 10", "nyq is 10",
   "forced-unfolding in VEL around 0", fill_nyq, nyq_fired },
 { "first-good-gate", NULL, "first-good-gate is 5", "first-g is 5",
   "threshold DBZ on DBZ above 200", fill_fgg, fgg_fired },
 { "optimal-beamwidth", NULL, "optimal-beamwidth is 4 degrees", "opt is 4 degrees",
   "remove-surface in DBZ", fill_surface, beamwidth_fired },
 { "surface-gate-shift", NULL, "surface-gate-shift is 0", "surface-g is 0",
   "remove-surface in DBZ", fill_surface, gateshift_fired },
 { "freckle-threshold", NULL, "freckle-threshold is 10", "freckle-t is 10",
   FRECKLE, fill_ramp, ramp_unflagged },
 { "freckle-average", NULL, "freckle-average is 3 gates", "freckle-a is 3 gates",
   FRECKLE, fill_ramp, ramp_unflagged },
 { "deglitch-threshold", NULL, "deglitch-threshold is 10", "deglitch-t is 10",
   GLITCH, fill_spike, spike_kept },
  { "deglitch-min-gates", "deglitch-threshold is 5", "deglitch-min-gates is 4", "deglitch-m is 4",
   GLITCH, fill_spike_holes, spike_removed },
 { "deglitch-radius", "deglitch-threshold is 7", "deglitch-radius is 5",
   "deglitch-ra is 5", GLITCH, fill_two_spikes, spike_removed },
 /* flag-glitches keeps a static ring buffer that only ever grows.  The row
  * above leaves it sized for radius 5 (11 values); this row's baseline runs
  * radius 3 (the default) afterwards, so its window must still be 7 wide.
  * Spikes at gates 34 and 43, threshold 1: gate 43's 7-wide window (40-46)
  * does not reach gate 34, so the baseline does not flag it.  Indexing the
  * ring modulo its capacity (11) instead of the window leaves gate 34 in the
  * running sum, and the baseline wrongly flags gate 43; radius 5 (an 11-wide
  * window) genuinely does. */
 { "deglitch-radius (3 after 5)", "deglitch-threshold is 1",
   "deglitch-radius is 5", "deglitch-ra is 5",
   GLITCH, fill_far_spikes, gate43_removed },
};

/* ---- driver -------------------------------------------------------------- */

/* One case.  Returns the row's predicate, or -1 if the text was rejected. */
static int run_case(const Row *row, const char *once_text)
{
    char *once = NULL;
    int ok;

    edcmd_reset_seds(WIN);
    row->fill();
    if (once_text) {
        once = row->context ? g_strdup_printf("%s\n%s", row->context, once_text)
                            : g_strdup(once_text);
        ok = edcmd_run(EDCMD_ONCE, once);
        g_free(once);
        if (!ok) return -1;
    } else if (row->context) {
        edcmd_run(EDCMD_ONCE, row->context);
    }
    ok = edcmd_run(EDCMD_FER, row->fer);
    if (!ok) return -1;
    return row->nondefault();
}

/* The surface and min-gates rows lean on parts of the editor that are broken
 * today (the Radx reader does not fill AGL or beam width; the min-gates
 * handler never matches), so their oracles cannot be exercised by the rows
 * themselves.  Check them here by setting the inputs directly, bypassing the
 * broken pieces: if the oracle disagrees with the implementation given good
 * inputs, the oracle is wrong. */
static void oracle_self_check(void)
{
    struct solo_edit_stuff *seds;
    float save_agl = dgi->dds->asib->altitude_agl;
    float save_vbw = dgi->dds->radd->vert_beam_width;
    int want, got;

    dgi->dds->asib->altitude_agl = ray_agl_m * 0.001;
    dgi->dds->radd->vert_beam_width = file_vbw_deg;

    seds = edcmd_reset_seds(WIN);
    fill_surface();
    g_assert_true(edcmd_run(EDCMD_FER, "remove-surface in DBZ"));
    want = edcmd_expected_surface_gate(dgi, ray_agl_m, file_vbw_deg, -3);
    got = first_bad_gate();
    if (got != want) FAIL("oracle: default surface gate %d, expected %d", got, want);

    seds = edcmd_reset_seds(WIN);
    seds->optimal_beamwidth = 4.0;
    fill_surface();
    g_assert_true(edcmd_run(EDCMD_FER, "remove-surface in DBZ"));
    want = edcmd_expected_surface_gate(dgi, ray_agl_m, 4.0, -3);
    got = first_bad_gate();
    if (got != want) FAIL("oracle: 4-degree surface gate %d, expected %d", got, want);

    seds = edcmd_reset_seds(WIN);
    seds->surface_gate_shift = 0;
    fill_surface();
    g_assert_true(edcmd_run(EDCMD_FER, "remove-surface in DBZ"));
    want = edcmd_expected_surface_gate(dgi, ray_agl_m, file_vbw_deg, 0);
    got = first_bad_gate();
    if (got != want) FAIL("oracle: shift-0 surface gate %d, expected %d", got, want);

    dgi->dds->asib->altitude_agl = save_agl;
    dgi->dds->radd->vert_beam_width = save_vbw;

    seds = edcmd_reset_seds(WIN);
    g_assert_true(edcmd_run(EDCMD_ONCE, "deglitch-threshold is 5"));
    seds->deglitch_min_bins = 4;
    fill_spike_holes();
    g_assert_true(edcmd_run(EDCMD_FER, GLITCH));
    if (!spike_removed()) FAIL("oracle: min-gates 4 did not flag the spike");
}

/* shift-field into a field with a different scale: each shifted gate is
 * rescaled from its own source gate, dst[i] = rescale(src[i - n]).  (The
 * rescaling branch used to take *ss + i - n, the first gate's value plus an
 * offset.)  SHF is established with DBZ's scale, then its scale is doubled
 * and bias moved; gates-shifted is 3. */
/* a steep ramp, so gate i is distinguishable from "gate 0 plus i" */
static void fill_steep(void)
{
    int g;
    short *s = fld("DBZ", NULL);
    for (g = 0; g < ngates; g++) s[g] = (short)(1000 + 7 * g);
}

static void shift_rescale_check(void)
{
    struct solo_edit_stuff *seds;
    int fnd, fns, g, nbad = 0;
    float ss, sb, ds, db;
    short *src, *dst, bad, want;

    seds = edcmd_reset_seds(WIN);
    fill_shift();
    g_assert_true(edcmd_run(EDCMD_FER, "establish-and-reset DBZ to SHF"));
    fnd = dd_find_field(dgi, "SHF");
    fns = dd_find_field(dgi, "DBZ");
    g_assert_cmpint(fnd, >=, 0);
    ss = dgi->dds->parm[fns]->parameter_scale;
    sb = dgi->dds->parm[fns]->parameter_bias;
    ds = dgi->dds->parm[fnd]->parameter_scale = ss * 2.0f;
    db = dgi->dds->parm[fnd]->parameter_bias = sb + 5.0f;

    seds = edcmd_reset_seds(WIN);
    seds->gates_of_shift = 3;
    fill_steep();
    g_assert_true(edcmd_run(EDCMD_FER, "shift-field DBZ put-in SHF"));
    src = fld("DBZ", NULL);
    dst = fld("SHF", &bad);
    for (g = 3; g < ngates; g++) {
        float x = ((float)src[g - 3] - sb) * (1.0f / ss);
        want = (short)(x * ds + db + .5f);
        if (dst[g] != want && nbad++ < 5)
            FAIL("shift-field with a different scale: gate %d is %d, "
                 "expected %d", g, dst[g], want);
    }
    if (nbad) FAIL("shift-field with a different scale: %d bad gates", nbad);
    for (g = 0; g < 3; g++)
        if (dst[g] != bad) FAIL("shift-field: gate %d not bad-filled", g);
    /* the shift row reuses SHF with the source's scale */
    dgi->dds->parm[fnd]->parameter_scale = ss;
    dgi->dds->parm[fnd]->parameter_bias = sb;
    seds = edcmd_reset_seds(WIN);
}

static void settings_action(GtkWidget *main_window, gpointer user_data)
{
    char path[512];
    float *agl, vbw[1];
    int nrays, nfile, r, i, ray = -1;

    (void)main_window;
    (void)user_data;

    g_snprintf(path, sizeof(path), "%s%s", CF2_DIR, CF2_FILE);
    nfile = nco_nrays(path);
    agl = g_new0(float, nfile);
    g_assert_true(nco_series(path, "altitude_agl", nfile, agl));
    g_assert_true(nco_series(path, "radar_beam_width_v", 1, vbw));
    file_vbw_deg = vbw[0];

    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, &nrays);
    g_assert_cmpint(nrays, ==, nfile);
    edcmd_reset_seds(WIN);
    /* a downward ray, so the surface rows have a ground intersection */
    for (r = 0; r < nrays && ray < 0; r++) {
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        if (dgi->dds->ra->elevation < -0.3) ray = r;
    }
    g_assert_cmpint(ray, >=, 0);
    ray_agl_m = agl[ray];
    ngates = edcmd_ngates(dgi);
    g_assert_cmpint(ngates, >, 150);
    /* the Nyquist row needs the sweep's own Nyquist velocity above 15 m/s */
    g_assert_cmpfloat(dgi->dds->radd->eff_unamb_vel, >, 15.5);
    g_message("[one_time] ray %d, %d gates, AGL %.1f m, vbw %.2f, nyq %.2f",
              ray, ngates, ray_agl_m, file_vbw_deg,
              dgi->dds->radd->eff_unamb_vel);

    /* DBZ and VEL scale/bias must make the raw-value oracles above hold */
    g_assert_cmpfloat(fabs(dgi->dds->parm[dd_find_field(dgi, "VEL")]
                           ->parameter_bias), <, 1e-6);

    oracle_self_check();
    shift_rescale_check();

    for (i = 0; i < (int)G_N_ELEMENTS(rows); i++) {
        const Row *row = &rows[i];
        int base = run_case(row, NULL);
        int full = run_case(row, row->once_full);
        int abbr = run_case(row, row->once_abbrev);

        g_printerr("[%s] baseline %d, full %d, abbreviated %d\n", row->name,
                   base, full, abbr);
        if (base != 0)
            FAIL("%s: baseline (defaults) gave %d, expected the default result",
                 row->name, base);
        if (full != 1)
            FAIL("%s: \"%s\" had no effect (%d)", row->name, row->once_full,
                 full);
        if (abbr != 1)
            FAIL("%s: abbreviation \"%s\" had no effect (%d)", row->name,
                 row->once_abbrev, abbr);
    }
    g_free(agl);
    if (n_fail)
        g_error("%d one-time-setting failures (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.onetimesettings",
                               settings_action, NULL);
}
