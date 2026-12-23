/* test_cmds_boundary.c
 *
 * Editor command audit: use-boundary and dont-use-boundary.
 *
 * 1. In memory, on one ray: "dont-use-boundary" lifts the boundary for the
 *    commands after it, "use-boundary" puts it back, and neither changes what
 *    the commands before it did.  Tried with several following commands.
 * 2. Through the real editor ("OK Do It!") on a copy of a sweep, with a box
 *    drawn as a boundary: the switch must not leak into the next ray, whose
 *    commands start with the boundary in force again.
 * 3. A second "OK Do It!" with no boundary drawn: "use-boundary" then has
 *    nothing to restrict to, and must not pick up the gates of the last ray
 *    of the previous edit.
 *
 * Every failure is reported; the test fails once at the end.
 */

#include "test_edit_gui.h"
#include <math.h>

#include "edit_cmd_helpers.h"
#include "nc_oracle.h"

#define WIN 4
#define B1 20
#define B2 60

static char *g_dir, *g_file;
static struct dd_general_info *dgi;

/* ---- 1: on one ray ------------------------------------------------------ */

typedef struct {
    const char *cmd;
    double in, out;             /* every gate; NAN = deleted */
} CmdRow;

static const CmdRow cmd_rows[] = {
    { "unconditional-delete in TV",               7,  NAN },
    { "assign-value 5 to TV",                     7,  5 },
    { "absolute-value of TV",                    -7,  7 },
    { "threshold TV on TV above 6",               7,  NAN },
    { "remove-ring in TV from 0 to 9999 km.",     7,  NAN },
    { "remove-storm-motion in TV of 0 deg 11 mps", 7, 18 },
};

static void one_ray(void)
{
    static const struct { const char *name, *fmt; int bnd, all; } forms[] = {
        { "boundary", "%s", 1, 0 },
        { "use-boundary", "use-boundary\n%s", 1, 0 },
        { "dont-use-boundary", "dont-use-boundary\n%s", 1, 1 },
        { "dont, then use", "dont-use-boundary\nuse-boundary\n%s", 1, 0 },
        { "use, then dont", "use-boundary\ndont-use-boundary\n%s", 1, 1 },
        { "dont after the command", "%s\ndont-use-boundary", 1, 0 },
        { "use after the command", "dont-use-boundary\n%s\nuse-boundary",
          1, 1 },
        { "no boundary, dont-use-boundary", "dont-use-boundary\n%s", 0, 1 },
        { "no boundary, use-boundary", "use-boundary\n%s", 0, 1 },
    };
    guint i, k;
    int g, ng = edcmd_ngates(dgi);

    for (i = 0; i < G_N_ELEMENTS(cmd_rows); i++)
        for (k = 0; k < G_N_ELEMENTS(forms); k++) {
            const CmdRow *r = &cmd_rows[i];
            struct solo_edit_stuff *seds = edcmd_reset_seds(WIN);
            char *fer = g_strdup_printf(forms[k].fmt, r->cmd);
            char what[128];

            /* unconditional-delete refuses to run with no boundary drawn */
            if (!forms[k].bnd && i == 0) { g_free(fer); continue; }
            g_snprintf(what, sizeof(what), "%s: %s", forms[k].name, r->cmd);
            dgi->dds->ryib->azimuth = 0;
            dgi->dds->ryib->elevation = 0;
            edcmd_make_field(dgi, "TV", 100, 0);
            edcmd_fill(dgi, "TV", r->in);
            edcmd_set_boundary(B1, B2);
            if (!forms[k].bnd) {        /* as dd_edd does without one; the */
                seds->boundary_exists = seds->use_boundary = NO;
                seds->boundary_mask = seds->all_ones_array;
            }                           /* array keeps its old contents */
            if (!edcmd_run(EDCMD_FER, fer) || seds->punt)
                TEG_CHECK(FALSE, "%s: rejected", what);
            for (g = 0; g < ng; g++)
                teg_failures += edcmd_expect(dgi, what, "TV", g,
                    forms[k].all || (g >= B1 && g <= B2) ? r->out : r->in);
            g_free(fer);
        }
}

/* ---- 2 and 3: through the editor ----------------------------------------- */

/* the box, in km east and north of the radar */
#define XW 8.
#define XE 20.
#define YS -7.
#define YN 10.

static void draw_box(void)
{
    const double c[4][2] = { { XW, YS }, { XE, YS }, { XE, YN }, { XW, YN } };
    struct boundary_stuff *sebs = return_se_bnd_struct();
    struct solo_click_info sci;
    int i;

    for (i = 0; i < 4; i++) {
        memset(&sci, 0, sizeof(sci));
        sci.frame = 0;
        sci.x = lround(c[i][0] * 1000);
        sci.y = lround(c[i][1] * 1000);
        xse_add_bnd_pt(&sci, sebs->current_boundary);
    }
}

/* 1 inside the box, 0 outside, -1 within a gate of its edge */
static int where(double az, double rng_m, double gs)
{
    double x = rng_m * sin(az * M_PI / 180) * .001;
    double y = rng_m * cos(az * M_PI / 180) * .001;
    double in = MIN(MIN(x - XW, XE - x), MIN(y - YS, YN - y));
    if (fabs(in) < 1.5 * gs * .001) return -1;
    return in > 0;
}

/* `field` must hold `in` inside the box and `out` outside; NAN = as before */
static void check_field(const char *what, const char *field, double in,
                        double out, const TegSweep *before, const float *az)
{
    TegSweep *s = teg_read_field(g_dir, g_file, field, 0);
    int r, g, nin = 0, nout = 0, bad_in = 0, bad_out = 0;
    double gs;

    TEG_CHECK(s != NULL, "%s: %s unreadable", what, field);
    if (!s) return;
    gs = s->rng[1] - s->rng[0];
    for (r = 0; r < s->nrays; r++)
        for (g = 0; g < s->ncells; g++) {
            int w = where(az[r], s->rng[g], gs);
            double want, got = s->v[r * s->ncells + g];
            if (w < 0) continue;
            want = w ? in : out;
            if (isnan(want)) want = before->v[r * s->ncells + g];
            if (w) nin++; else nout++;
            if (fabs(got - want) > .02) { if (w) bad_in++; else bad_out++; }
        }
    TEG_CHECK(nin > 200 && nout > 200, "%s: degenerate box (%d, %d)", what,
              nin, nout);
    TEG_CHECK(bad_in == 0, "%s: %s wrong at %d of %d gates inside the "
              "boundary", what, field, bad_in, nin);
    TEG_CHECK(bad_out == 0, "%s: %s wrong at %d of %d gates outside the "
              "boundary", what, field, bad_out, nout);
    teg_sweep_free(s);
}

static void boundary_action(GtkWidget *main_window, gpointer user_data)
{
    TegSweep *vu0, *vel0;
    float *az;
    gchar *path;
    int n;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    dgi = edcmd_load_sweep(WIN, "./", g_file, CFRADIAL_FMT, NULL);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    g_assert_cmpint(edcmd_ngates(dgi), >, B2 + 10);
    n = return_sed_stuff()->se_frame;
    one_ray();
    edcmd_reset_seds(WIN);
    return_sed_stuff()->se_frame = n;   /* the editor's own scratch window */

    path = g_build_filename(g_dir, g_file, NULL);
    n = nco_nrays(path);
    az = g_new0(float, n);
    g_assert_true(nco_series(path, "azimuth", n, az));
    vu0 = teg_read_field(g_dir, g_file, "VU", 0);
    vel0 = teg_read_field(g_dir, g_file, "VEL", 0);
    g_assert_nonnull(vu0);
    g_assert_nonnull(vel0);
    g_assert_cmpint(vu0->nrays, ==, n);

    show_edit_widget(NULL, GINT_TO_POINTER(0));
    test_app_runner_pump(20);
    draw_box();
    /* VU is edited first in each ray: with the boundary, unless the
     * dont-use-boundary at the end of the ray before is still in force */
    teg_do_it(0, "assign-value 7 to VU\ndont-use-boundary\n"
              "assign-value 5 to VG\nuse-boundary\nassign-value 9 to VG\n"
              "dont-use-boundary\n");
    check_field("boundary first in the ray", "VU", 7, NAN, vu0, az);
    check_field("dont-use-boundary, use-boundary", "VG", 9, 5, NULL, az);
    check_field("not edited", "VEL", NAN, NAN, vel0, az);

    /* the boundary is cleared by the edit */
    TEG_CHECK(!return_sed_stuff()->boundary_exists, "boundary still there");
    teg_do_it(0, "use-boundary\nassign-value 3 to VEL\n");
    check_field("use-boundary with none drawn", "VEL", 3, 3, NULL, az);

    teg_sweep_free(vu0);
    teg_sweep_free(vel0);
    g_free(az);
    g_free(path);
}

int main(int argc, char *argv[])
{
    int rc;

    g_test_init(&argc, &argv, NULL);
    g_unsetenv("SOLO_DONT_CLEAR_BOUNDARIES");
    g_dir = teg_stage_copy("ground/cf2");
    g_file = teg_first_file(g_dir, NULL);
    g_assert_nonnull(g_file);
    teg_enter(g_dir);
    rc = test_app_runner_run("org.lrose.soloiv.test.cmdsboundary",
                             boundary_action, NULL);
    teg_enter("/");
    teg_rm_tree(g_dir);
    return rc ? rc : (teg_failures != 0);
}
