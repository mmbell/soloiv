/* test_cmds_arith_flags.c
 *
 * Semantic tests, through the text command path, for the arithmetic and
 * bad-flag-mask editor commands.  Expected values are literals in physical
 * units (NAN = bad) taken from the help text, arithmetic and truth tables.
 *
 * Fields: A (scale 100, bias 0, bad -999), B and B2 (scale 10, bias 50),
 * C (scale 20, bias -40, bad -7777), so sources and destinations differ in
 * scale, bias and bad flag.
 *
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <math.h>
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
#define NPT 5
#define X NAN

extern GString *gs_complaints;

static int n_fail;
static struct dd_general_info *dgi;
static struct solo_edit_stuff *seds;
static int ngates;

#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

/* the five gates the tables describe: both ends and three near the start */
static int gate_of(int i) { return i < NPT - 1 ? i : ngates - 1; }

static const double A0[NPT] = { -12, 2, X, X, 3 };
static const double B0[NPT] = { 4, X, -2.5, X, -6 };
static const double B20[NPT] = { -1, 8, X, X, 2.5 };
static const double C0[NPT] = { 1, 1, 1, 1, 1 };

static void field(const char *name, float scale, float bias, int bad,
                  const double *v)
{
    char buf[16];
    int i;

    edcmd_make_field(dgi, name, scale, bias);
    g_strlcpy(buf, name, sizeof(buf));
    dgi->dds->parm[dd_find_field(dgi, buf)]->bad_data = bad;
    edcmd_fill(dgi, name, NAN);
    if (v)
        for (i = 0; i < NPT; i++) edcmd_set(dgi, name, gate_of(i), v[i]);
}

static void standard_fields(void)
{
    seds = edcmd_reset_seds(WIN);
    field("A", 100, 0, -999, A0);
    field("B", 10, 50, -32768, B0);
    field("B2", 10, 50, -32768, B20);
    field("C", 20, -40, -7777, C0);
}

static void run(const char *cmd)
{
    if (!edcmd_run(EDCMD_FER, cmd)) FAIL("%s: did not parse", cmd);
}

static void expect(const char *what, const char *name, int i, double want)
{
    n_fail += edcmd_expect(dgi, what, name, gate_of(i), want);
}

/* ---- arithmetic ---------------------------------------------------------- */

typedef struct {
    const char *cmd;
    const char *dst;
    double want[NPT];
} Row;

static const Row arith[] = {
    { "absolute-value of A", "A", { 12, 2, X, X, 3 } },
    { "absolute-value of B", "B", { 4, X, 2.5, X, 6 } },

    { "add-value 1.5 to B put-in B",  "B",   { 5.5, X, -1, X, -4.5 } },
    { "add-value -1.5 to A put-in A", "A",   { -13.5, .5, X, X, 1.5 } },
    { "add-value 1.5 to B put-in C",  "C",   { 5.5, X, -1, X, -4.5 } },
    { "add-value 1.5 to A put-in B",  "B",   { -10.5, 3.5, X, X, 4.5 } },
    { "add-value 1.5 to B put-in NN", "NN",  { 5.5, X, -1, X, -4.5 } },

    /* one bad input: the other value is substituted */
    { "add-field A to B put-in C",   "C",  { -8, 2, -2.5, X, -3 } },
    { "add-field B to A put-in C",   "C",  { -8, 2, -2.5, X, -3 } },
    { "add-field A to B put-in A",   "A",  { -8, 2, -2.5, X, -3 } },
    { "add-field A to B put-in B",   "B",  { -8, 2, -2.5, X, -3 } },
    { "add-field B to B2 put-in B2", "B2", { 3, 8, -2.5, X, -3.5 } },
    { "add-field A to B put-in NS",  "NS", { -8, 2, -2.5, X, -3 } },

    /* "subtract X from Y" is Y - X */
    { "subtract A from B put-in C",   "C",  { 16, X, X, X, -9 } },
    { "subtract B from A put-in A",   "A",  { -16, X, X, X, 9 } },
    { "subtract B from B2 put-in B2", "B2", { -5, X, X, X, 8.5 } },
    { "subtract A from B put-in ND",  "ND", { 16, X, X, X, -9 } },

    { "mult-fields A by B put-in C",   "C",  { -48, X, X, X, -18 } },
    { "mult-fields B by B2 put-in B2", "B2", { -4, X, X, X, -15 } },

    /* first field wins, second fills its holes */
    { "merge-field A with B put-in C",   "C",  { -12, 2, -2.5, X, 3 } },
    { "merge-field B with A put-in C",   "C",  { 4, 2, -2.5, X, -6 } },
    { "merge-field B with B2 put-in B2", "B2", { 4, 8, -2.5, X, -6 } },
    { "merge-field A with B put-in B",   "B",  { -12, 2, -2.5, X, 3 } },

    { "multiply B by 2 put-in B",     "B", { 8, X, -5, X, -12 } },
    { "multiply A by -0.5 put-in A",  "A", { 6, -1, X, X, -1.5 } },
    { "multiply B by -1.5 put-in C",  "C", { -6, X, 3.75, X, 9 } },
    { "multiply A by 2 put-in B",     "B", { -24, 4, X, X, 6 } },

    { "exponentiate B by 2 put-in C",    "C", { 16, X, 6.25, X, 36 } },
    { "exponentiate B by 2 put-in B",    "B", { 16, X, 6.3, X, 36 } },
    /* a negative base to a fractional power has no value */
    { "exponentiate A by 0.5 put-in C",  "C", { X, 1.4142, X, X, 1.7321 } },
    { "exponentiate A by -1 put-in A",   "A", { -.0833, .5, X, X, .3333 } },

    /* results that do not fit the destination's 16 bits become bad */
    { "multiply A by 200 put-in A",  "A", { X, X, X, X, X } },
    { "multiply B by 2000 put-in C", "C", { X, X, X, X, X } },
    { "add-value 400 to A put-in A", "A", { X, X, X, X, X } },
    { "assign-value 1000 to A",      "A", { X, X, X, X, X } },

    { "assign-value 2.5 to B", "B", { 2.5, 2.5, 2.5, 2.5, 2.5 } },
    { "assign-value -7 to C",  "C", { -7, -7, -7, -7, -7 } },
};

/* boundary: gates [1,2] only; every other gate of an existing destination
 * keeps what it held before the command */
static void arithmetic(void)
{
    guint r;
    int i, bounded;

    for (r = 0; r < G_N_ELEMENTS(arith); r++) {
        const Row *row = &arith[r];
        for (bounded = 0; bounded < 2; bounded++) {
            const double *before = NULL;
            char *what = g_strdup_printf("%s%s", row->cmd,
                                         bounded ? " [bounded]" : "");
            if (!strcmp(row->dst, "A")) before = A0;
            else if (!strcmp(row->dst, "B")) before = B0;
            else if (!strcmp(row->dst, "B2")) before = B20;
            else if (!strcmp(row->dst, "C")) before = C0;
            if (bounded && !before) { g_free(what); continue; }

            standard_fields();
            if (bounded) edcmd_set_boundary(1, 2);
            run(row->cmd);
            if (seds->punt) FAIL("%s: punted", what);
            else
                for (i = 0; i < NPT; i++) {
                    int inside = !bounded || i == 1 || i == 2;
                    expect(what, row->dst, i,
                           inside ? row->want[i] : before[i]);
                }
            g_free(what);
        }
    }
}

/* Only the ratios of rain rates are asserted: each 0.1*X*dB step of 1
 * is a factor of ten, whatever the leading coefficient. */
static void rain(const char *cmd, double step_db)
{
    double dbz[NPT], r0, r1, r2;

    dbz[0] = 40 - step_db; dbz[1] = 40; dbz[2] = 40 + step_db;
    dbz[3] = X; dbz[4] = 95;    /* far too large for scale 1000 */

    standard_fields();
    field("Z", 100, 0, -32768, dbz);
    field("R", 1000, 0, -7777, NULL);
    run(cmd);
    r0 = edcmd_get(dgi, "R", gate_of(0));
    r1 = edcmd_get(dgi, "R", gate_of(1));
    r2 = edcmd_get(dgi, "R", gate_of(2));
    if (!(r0 > 0 && fabs(r1 / r0 - 10) < .1 && fabs(r2 / r1 - 10) < .1))
        FAIL("%s: rates %g %g %g are not a decade apart", cmd, r0, r1, r2);
    expect(cmd, "R", 3, X);
    expect(cmd, "R", 4, X);
}

/* ---- flagged operations -------------------------------------------------- */

static const Row flagged[] = {   /* gates 0-3 flagged, the last one not */
    { "flagged-add of 1.5 in B",       "B", { 5.5, X, -1, X, -6 } },
    { "flagged-add of -1.5 in A",      "A", { -13.5, .5, X, X, 3 } },
    { "flagged-add of 400 in A",       "A", { X, X, X, X, 3 } },
    { "flagged-multiply by -1 in B",   "B", { -4, X, 2.5, X, -6 } },
    { "flagged-multiply by 0.5 in B",  "B", { 2, X, -1.2, X, -6 } },
    { "flagged-multiply by 1000 in A", "A", { X, X, X, X, 3 } },
    { "flagged-assign of 2.5 in B",    "B", { 2.5, 2.5, 2.5, 2.5, -6 } },
};

static void flagged_ops(void)
{
    guint r;
    int i, bounded;

    for (r = 0; r < G_N_ELEMENTS(flagged); r++) {
        const Row *row = &flagged[r];
        const double *before = row->dst[0] == 'A' ? A0 : B0;
        for (bounded = 0; bounded < 2; bounded++) {
            char *what = g_strdup_printf("%s%s", row->cmd,
                                         bounded ? " [bounded]" : "");
            standard_fields();
            for (i = 0; i < 4; i++) seds->bad_flag_mask_array[gate_of(i)] = 1;
            if (bounded) edcmd_set_boundary(1, 2);
            run(row->cmd);
            for (i = 0; i < NPT; i++) {
                int inside = !bounded || i == 1 || i == 2;
                expect(what, row->dst, i, inside ? row->want[i] : before[i]);
            }
            g_free(what);
        }
    }
}

/* ---- the flag mask ------------------------------------------------------- */

#define NV 8
static const double V[NV] = { -5, 4.9, 5, 5.1, 10, 10.1, -1, X };

static int cond(const char *where, double v)
{
    if (!strcmp(where, "below")) return v < 5;
    if (!strcmp(where, "above")) return v > 5;
    return v >= 5 && v <= 10;
}

/* op x where x prior flag x gate value x inside/outside the boundary */
static void truth_tables(void)
{
    static const char *ops[] = { "set", "and", "or", "xor" };
    static const char *wheres[] = { "below", "above", "between" };
    int o, w, prior, bounded, g;

    for (o = 0; o < 4; o++)
    for (w = 0; w < 3; w++)
    for (prior = 0; prior < 2; prior++)
    for (bounded = 0; bounded < 2; bounded++) {
        char *cmd = g_strdup_printf("%s-bad-flags when B %s %s", ops[o],
                                    wheres[w], w == 2 ? "5 and 10" : "5");
        standard_fields();
        for (g = 0; g < ngates; g++) {
            edcmd_set(dgi, "B", g, V[g % NV]);
            seds->bad_flag_mask_array[g] = prior;
        }
        if (bounded) edcmd_set_boundary(3, ngates - 4);
        run(cmd);
        for (g = 0; g < ngates; g++) {
            double v = V[g % NV];
            int bad = isnan(v), c = !bad && cond(wheres[w], v), want;
            int inside = !bounded || (g >= 3 && g <= ngates - 4);

            if (o == 0) want = inside && c;
            else if (!inside) want = prior;
            else if (o == 1) want = prior && c;
            else if (o == 2) want = prior || c;
            else want = prior ^ c;

            if (seds->bad_flag_mask_array[g] != want) {
                FAIL("%s%s prior=%d gate %d (value %g): flag %d, expected %d",
                     cmd, bounded ? " [bounded]" : "", prior, g, v,
                     seds->bad_flag_mask_array[g], want);
                break;
            }
        }
        g_free(cmd);
    }
}

/* run cmd on B = V[] cycled and check flag[g] against want(value) */
static void set_flags_case(const char *cmd, int (*want)(double))
{
    int g;

    standard_fields();
    for (g = 0; g < ngates; g++) edcmd_set(dgi, "B", g, V[g % NV]);
    run(cmd);
    for (g = 0; g < ngates; g++)
        if (seds->bad_flag_mask_array[g] != want(V[g % NV])) {
            FAIL("%s: gate %d (value %g) flag %d", cmd, g, V[g % NV],
                 seds->bad_flag_mask_array[g]);
            break;
        }
}

static int above5(double v) { return v > 5; }
static int below5(double v) { return v < 5; }
static int within1(double v) { return v >= -1 && v <= 1; }
static int isbad(double v) { return isnan(v) != 0; }

static void mask_commands(void)
{
    int g, n;

    /* abbreviations the parser accepts for <where> */
    set_flags_case("set-bad-flags when B ab 5", above5);
    set_flags_case("set-bad-flags when B abov 5", above5);
    set_flags_case("set-bad-flags when B bel 5", below5);
    set_flags_case("set-bad-flags when B between -1. and 1.", within1);
    set_flags_case("copy-bad-flags from B", isbad);

    standard_fields();
    n = seds->max_gates;
    for (g = 0; g < n; g++) seds->bad_flag_mask_array[g] = g % 2;
    run("complement-bad-flags");
    for (g = 0; g < ngates; g++)
        if (seds->bad_flag_mask_array[g] != !(g % 2)) {
            FAIL("complement-bad-flags: gate %d", g);
            break;
        }
    run("clear-bad-flags");
    for (g = 0; g < n; g++)
        if (seds->bad_flag_mask_array[g]) {
            FAIL("clear-bad-flags: gate %d", g);
            break;
        }

    /* copy-bad-flags leaves flags outside the boundary alone */
    standard_fields();
    seds->bad_flag_mask_array[0] = 1;
    edcmd_set_boundary(1, 2);
    run("copy-bad-flags from B");
    if (seds->bad_flag_mask_array[0] != 1 ||
        seds->bad_flag_mask_array[1] != 1 ||
        seds->bad_flag_mask_array[2] != 0 ||
        seds->bad_flag_mask_array[3] != 0)
        FAIL("copy-bad-flags [bounded]");

    /* assert-bad-flags before any command has touched the mask: nothing
     * flagged, nothing to do (and no crash) */
    standard_fields();
    seds->bad_flag_mask = NULL;          /* as at program start */
    run("assert-bad-flags in A");
    for (g = 0; g < NPT; g++) expect("assert, fresh mask", "A", g, A0[g]);

    standard_fields();
    seds->bad_flag_mask = NULL;
    seds->bad_flag_mask_array[0] = seds->bad_flag_mask_array[ngates - 1] = 1;
    run("assert-bad-flags in A");
    expect("assert", "A", 0, X);
    expect("assert", "A", 1, 2);
    expect("assert", "A", 4, X);

    standard_fields();
    for (g = 0; g < ngates; g++) seds->bad_flag_mask_array[g] = 1;
    edcmd_set_boundary(1, 1);
    run("assert-bad-flags in B");
    expect("assert [bounded]", "B", 0, 4);
    expect("assert [bounded]", "B", 2, -2.5);
    expect("assert [bounded]", "B", 4, -6);
}

/* gates past the clip gate have no valid boundary mask or flags */
static void clip_gate(void)
{
    static const char *cmds[] = {
        "assign-value 2 to B",
        "complement-bad-flags\nflagged-assign of 2 in B",
    };
    int c, saved;

    for (c = 0; c < 2; c++) {
        standard_fields();
        saved = dgi->clip_gate;
        edcmd_set_boundary(0, ngates - 1);
        dgi->clip_gate = saved - 10;
        run(cmds[c]);
        dgi->clip_gate = saved;
        n_fail += edcmd_expect(dgi, cmds[c], "B", saved - 10, 2);
        n_fail += edcmd_expect(dgi, cmds[c], "B", saved, -6);
    }
}

/* ---- missing fields ------------------------------------------------------ */

static void missing_fields(void)
{
    static const char *cmds[] = {
        "absolute-value of QQ",
        "add-value 1 to QQ put-in B",
        "add-field QQ to B put-in B",
        "add-field B to QQ put-in B",
        "subtract QQ from B put-in B",
        "subtract B from QQ put-in B",
        "mult-fields QQ by B put-in B",
        "mult-fields B by QQ put-in B",
        "merge-field QQ with B put-in B",
        "merge-field B with QQ put-in B",
        "multiply QQ by 2 put-in B",
        "exponentiate QQ by 2 put-in B",
        "rain-rate QQ by 0.7 put-in B",
        "assign-value 1 to QQ",
        "flagged-assign of 1 in QQ",
        "flagged-add of 1 in QQ",
        "flagged-multiply by 2 in QQ",
        "assert-bad-flags in QQ",
        "copy-bad-flags from QQ",
        "set-bad-flags when QQ above 1",
        "and-bad-flags when QQ above 1",
        "or-bad-flags when QQ below 1",
        "xor-bad-flags when QQ between 1 and 2",
    };
    guint c;
    int i;

    for (c = 0; c < G_N_ELEMENTS(cmds); c++) {
        standard_fields();
        seds->bad_flag_mask_array[0] = 1;
        run(cmds[c]);
        if (!seds->punt) FAIL("%s: did not punt", cmds[c]);
        if (!strstr(gs_complaints->str, "QQ"))
            FAIL("%s: no message naming the field", cmds[c]);
        for (i = 0; i < NPT; i++) expect(cmds[c], "B", i, B0[i]);
    }
}

static void run_tests(GtkWidget *win, gpointer user_data)
{
    int nrays;

    (void)win; (void)user_data;
    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, &nrays);
    g_assert_cmpint(nrays, >, 0);
    g_assert_cmpint(edcmd_next_ray(dgi), >, 0);
    ngates = edcmd_ngates(dgi);
    g_assert_cmpint(ngates, >, 30);

    arithmetic();
    rain("rain-rate Z by 0.714285714 put-in R", 14);
    rain("rain-rate Z by 0 put-in R", 14);       /* 0 = default exponent */
    rain("rain-rate Z by 0.5 put-in R", 20);
    flagged_ops();
    truth_tables();
    mask_commands();
    clip_gate();
    missing_fields();

    if (n_fail)
        g_error("%d failing checks", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.cmdsarithflags",
                               run_tests, NULL);
}
