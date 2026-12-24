/* test_cmds_velocity.c
 *
 * Editor command audit: BB-unfolding with all of its settings, the wind
 * settings, remove-aircraft-motion, remove-storm-motion and the
 * remove-surface family, through the text command path on a real ray.
 *
 * Oracles, all in m/s:
 *   unfolding   a known true profile is folded into +-Nyquist and must come
 *               back;
 *   motion/wind the beam is a unit vector (east, north, up) built here from
 *               the platform angles by plain rotations; what a motion adds to
 *               the radial velocity is its dot product with that vector;
 *   surface     the exact range at which a straight beam meets a sphere.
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
#define D2R (M_PI / 180.)

extern GString *gs_complaints;

static int n_fail;
static struct dd_general_info *dgi;
static int ng;

#define FAIL(...) G_STMT_START { n_fail++; \
    g_printerr("FAIL: "); g_printerr(__VA_ARGS__); g_printerr("\n"); } G_STMT_END

static const struct { float scale, bias; } packs[] = {
    { 100.f, 0.f }, { 50.f, 1000.f }, { 10.f, -300.f }
};

static void run(const char *what, const char *once, const char *fer)
{
    if (once && !edcmd_run(EDCMD_ONCE, once))
        FAIL("%s: one-time \"%s\" rejected", what, once);
    if (!edcmd_run(EDCMD_FER, fer))
        FAIL("%s: \"%s\" rejected", what, fer);
    if (return_sed_stuff()->punt)
        FAIL("%s: punted: %s", what, gs_complaints->str);
}

static void expect_refusal(const char *what, const char *once, const char *fer)
{
    struct solo_edit_stuff *seds = return_sed_stuff();

    if (once && !edcmd_run(EDCMD_ONCE, once))
        FAIL("%s: one-time \"%s\" rejected", what, once);
    if (!edcmd_run(EDCMD_FER, fer))
        FAIL("%s: \"%s\" was not accepted", what, fer);
    if (!seds->punt)
        FAIL("%s: the edit was not stopped", what);
    if (!gs_complaints->len)
        FAIL("%s: no message for the user", what);
    seds->punt = NO;
}

/* ---- the platform and the beam ------------------------------------------ */

typedef struct { double e, n, u; } Vec;

static double dot(Vec a, Vec b) { return a.e * b.e + a.n * b.n + a.u * b.u; }

static void zero_corrections(void)
{
    struct correction_d *c = dgi->dds->cfac;
    c->azimuth_corr = c->elevation_corr = c->heading_corr = c->roll_corr = 0;
    c->pitch_corr = c->drift_corr = c->rot_angle_corr = c->tilt_corr = 0;
    c->ew_gndspd_corr = c->ns_gndspd_corr = c->vert_vel_corr = 0;
}

/* A ground radar (PPI or RHI) pointing at az, el [deg]. */
static Vec aim_ground(int scan_mode, double az, double el)
{
    Vec b = { cos(el * D2R) * sin(az * D2R), cos(el * D2R) * cos(az * D2R),
              sin(el * D2R) };

    zero_corrections();
    dgi->dds->radd->scan_mode = scan_mode;
    dgi->dds->radd->radar_type = GROUND;
    dgi->dds->ryib->azimuth = az;
    dgi->dds->ryib->elevation = el;
    dgi->dds->ra->azimuth = az * D2R;
    dgi->dds->ra->elevation = el * D2R;
    return b;
}

typedef struct { double head, drift, pitch, roll, rot, tilt; } Attitude;

/* An aircraft tail radar [deg].  In the aircraft's own frame (x starboard,
 * y forward, z up) the beam turns about y, 0 = up and 90 = starboard, with
 * tilt forward of the plane of rotation; then roll, pitch, heading. */
static Vec aim_aircraft(Attitude a)
{
    struct platform_i *asib = dgi->dds->asib;
    double th = (a.rot + a.roll) * D2R, ti = a.tilt * D2R;
    double p = a.pitch * D2R, h = a.head * D2R;
    double x = cos(ti) * sin(th), y0 = sin(ti), z0 = cos(ti) * cos(th);
    double y = y0 * cos(p) - z0 * sin(p), z = z0 * cos(p) + y0 * sin(p);
    Vec b = { x * cos(h) + y * sin(h), y * cos(h) - x * sin(h), z };

    zero_corrections();
    dgi->dds->radd->scan_mode = AIR;
    dgi->dds->radd->radar_type = AIR_TAIL;
    asib->heading = a.head;
    asib->drift_angle = a.drift;
    asib->pitch = a.pitch;
    asib->roll = a.roll;
    asib->rotation_angle = a.rot;
    asib->tilt = a.tilt;
    dd_radar_angles(dgi->dds->asib, dgi->dds->cfac, dgi->dds->ra, dgi);
    return b;
}

static double fold(double v, double nyq)
{
    return v - 2 * nyq * floor((v + nyq) / (2 * nyq));
}

/* ---- BB-unfolding -------------------------------------------------------- */

/* A smooth profile from 2 to 2 + 2 amp and back; never more than about 3 m/s
 * from its running average of 4. */
static double smooth(int g, double amp)
{
    return 2 + amp * (1 - cos(2 * M_PI * g / ng));
}

static void set_nyquist(double nyq) { dgi->dds->radd->eff_unamb_vel = nyq; }

static void test_bb_profiles(void)
{
    guint p;
    int k, g;

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
        for (k = 0; k < 6; k++) {
            /* k: 0,1 smooth + and -; 2 a step of 0.8 Nyquist; 3 bad gates;
             * 4 a boundary; 5 the Nyquist velocity typed by the user */
            double nyq = 12.34, amp = k == 1 ? -35 : 35;
            char what[80];

            g_snprintf(what, sizeof(what), "BB-unfolding profile %d (scale %g,"
                       " bias %g)", k, packs[p].scale, packs[p].bias);
            edcmd_reset_seds(WIN);
            set_nyquist(k == 5 ? 25. : nyq);
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            for (g = 0; g < ng; g++) {
                double v = smooth(g, amp) + (k == 2 && g >= 100 ? -.8 * nyq : 0);
                edcmd_set(dgi, "TV", g, k == 3 && (g < 3 || g % 7 == 0
                                                   || g == ng - 1)
                          ? NAN : fold(v, nyq));
            }
            /* inside the boundary the profile starts out unfolded */
            if (k == 4) edcmd_set_boundary(5, 120);
            run(what, k == 5 ? "nyquist-velocity is 12.34" : NULL,
                "BB-unfolding in TV");
            for (g = 0; g < ng; g++) {
                double v = smooth(g, amp) + (k == 2 && g >= 100 ? -.8 * nyq : 0);
                double got = edcmd_get(dgi, "TV", g);

                if (k == 3 && (g < 3 || g % 7 == 0 || g == ng - 1)) {
                    n_fail += edcmd_expect(dgi, what, "TV", g, NAN);
                    continue;
                }
                if (k == 4 && (g < 5 || g > 120)) v = fold(v, nyq);
                /* the stored value and the fold are both rounded */
                if (isnan(got) || fabs(got - v) > 2 * edcmd_tol(dgi, "TV"))
                    FAIL("%s: gate %d is %g, expected %g", what, g, got, v);
            }
        }
}

/* A constant velocity, folded; what comes back shows where the running
 * average started and how many folds were allowed. */
typedef struct {
    const char *name, *once;
    double nyq, az, el;
    double ew, ns, ud;          /* winds of the ray header */
    double in, want;
} ConstRow;

static const ConstRow const_rows[] = {
 { "first good gate: starts on the data", NULL,
   10, 0, 0, 0, 0, 0, 5, 5 },
 { "wind of the header is not used by default", "ew-wind is 45",
   10, 90, 0, 45, 0, 0, 5, 5 },
 /* local wind, each component by itself: from the west blows toward +east */
 { "local ew-wind, looking east", "BB-use-local-wind\new-wind is 45",
   10, 90, 0, 0, 0, 0, 5, 45 },
 { "local ew-wind, looking west", "BB-use-local-wind\new-wind is 45",
   10, 270, 0, 0, 0, 0, -5, -45 },
 { "local ew-wind -45, looking east", "BB-use-local-wind\new-wind is -45",
   10, 90, 0, 0, 0, 0, -5, -45 },
 { "local ns-wind, looking north", "BB-use-local-wind\nns-wind is 45",
   10, 0, 0, 0, 0, 0, 5, 45 },
 { "local ns-wind, looking south", "BB-use-local-wind\nns-wind is 45",
   10, 180, 0, 0, 0, 0, -5, -45 },
 /* an updraft moves away from a beam that points up */
 { "vert-wind, updraft, beam up", "BB-use-local-wind\nvert-wind is 45",
   10, 0, 90, 0, 0, 0, 5, 45 },
 { "vert-wind, updraft, beam down", "BB-use-local-wind\nvert-wind is 45",
   10, 0, -90, 0, 0, 0, -5, -45 },
 { "vert-wind, downdraft, beam up", "BB-use-local-wind\nvert-wind is -45",
   10, 0, 90, 0, 0, 0, -5, -45 },
 /* cos 60 of the horizontal wind: 40 at elevation 60 */
 { "local wind at elevation 60", "BB-use-local-wind\new-wind is 80",
   10, 90, 60, 0, 0, 0, 0, 40 },
 { "local wind ignores the header's", "BB-use-local-wind\new-wind is 45",
   10, 90, 0, -45, 0, 0, 5, 45 },
 { "ac wind", "BB-use-ac-wind\new-wind is -45",
   10, 90, 0, 45, 0, 0, 5, 45 },
 { "ac wind, vertical", "BB-use-ac-wind",
   10, 0, 90, 0, 0, 45, 5, 45 },
 { "ac wind, vertical missing", "BB-use-ac-wind",
   10, 0, 90, 0, 0, -999, 5, 5 },
 { "back to the first good gate", "BB-use-local-wind\new-wind is 45\n"
   "BB-use-first-good-gate", 10, 90, 0, 0, 0, 0, 5, 5 },
 /* 5 needs two folds of 20 to reach 45 */
 { "max-pos-folds 2", "BB-use-local-wind\new-wind is 45\n"
   "BB-max-pos-folds is 2", 10, 90, 0, 0, 0, 0, 5, 45 },
 { "max-pos-folds 1", "BB-use-local-wind\new-wind is 45\n"
   "BB-max-pos-folds is 1", 10, 90, 0, 0, 0, 0, 5, 25 },
 { "max-pos-folds 0", "BB-use-local-wind\new-wind is 45\n"
   "BB-max-pos-folds is 0", 10, 90, 0, 0, 0, 0, 5, 5 },
 { "max-pos-folds 0, negative folds", "BB-use-local-wind\new-wind is -45\n"
   "BB-max-pos-folds is 0", 10, 90, 0, 0, 0, 0, -5, -45 },
 { "max-neg-folds 1", "BB-use-local-wind\new-wind is -45\n"
   "BB-max-neg-folds is 1", 10, 90, 0, 0, 0, 0, -5, -25 },
 { "max-neg-folds 0", "BB-use-local-wind\new-wind is -45\n"
   "BB-max-neg-folds is 0", 10, 90, 0, 0, 0, 0, -5, -5 },
 { "max-neg-folds 0, positive folds", "BB-use-local-wind\new-wind is 45\n"
   "BB-max-neg-folds is 0", 10, 90, 0, 0, 0, 0, 5, 45 },
 { "max-neg-folds typed as -1", "BB-use-local-wind\new-wind is -45\n"
   "BB-max-neg-folds is -1", 10, 90, 0, 0, 0, 0, -5, -25 },
 { "nyquist-velocity typed as -10", "BB-use-local-wind\new-wind is 45\n"
   "nyquist-velocity is -10", 17, 90, 0, 0, 0, 0, 5, 45 },
};

static void test_bb_const(void)
{
    guint p, i;
    int g;

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
        for (i = 0; i < G_N_ELEMENTS(const_rows); i++) {
            const ConstRow *r = &const_rows[i];
            char what[128];

            g_snprintf(what, sizeof(what), "BB-unfolding, %s (scale %g, "
                       "bias %g)", r->name, packs[p].scale, packs[p].bias);
            edcmd_reset_seds(WIN);
            aim_ground(SUR, r->az, r->el);
            set_nyquist(r->nyq);
            dgi->dds->asib->ew_horiz_wind = r->ew;
            dgi->dds->asib->ns_horiz_wind = r->ns;
            dgi->dds->asib->vert_wind = r->ud;
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            edcmd_fill(dgi, "TV", r->in);
            run(what, r->once, "BB-unfolding in TV");
            for (g = 0; g < ng; g += ng - 1)
                n_fail += edcmd_expect(dgi, what, "TV", g, r->want);
        }
}

/* On a ramp of 4 m/s per gate a gate is 4 (n + 1) / 2 above the average of
 * the n gates before it: 4 or 6 for n = 1 or 2, 22 for n = 10.  Folding by
 * 20 is recovered only when that is below the Nyquist velocity of 10. */
static void test_bb_average(void)
{
    const struct { int n, ok; } rows[] = { { 1, 1 }, { 10, 0 }, { 2, 1 } };
    guint i;
    int g;

    for (i = 0; i < G_N_ELEMENTS(rows); i++) {
        char what[80], once[80];
        int wrong = 0;

        g_snprintf(what, sizeof(what), "BB-gates-averaged %d", rows[i].n);
        g_snprintf(once, sizeof(once), "BB-gates-averaged is %d gates",
                   rows[i].n);
        edcmd_reset_seds(WIN);
        set_nyquist(10);
        edcmd_make_field(dgi, "TV", 50, 1000);
        for (g = 0; g < ng; g++)
            edcmd_set(dgi, "TV", g, g < 60 ? fold(1 + 4 * g, 10) : NAN);
        run(what, once, "BB-unfolding in TV");
        for (g = 0; g < 60; g++)
            if (!(fabs(edcmd_get(dgi, "TV", g) - (1 + 4 * g)) < .1)) wrong++;
        if ((wrong == 0) != rows[i].ok)
            FAIL("%s: %d of 60 gates of the ramp not recovered", what, wrong);
    }
    edcmd_reset_seds(WIN);
    set_nyquist(10);
    expect_refusal("BB-gates-averaged 0", "BB-gates-averaged is 0 gates",
                   "BB-unfolding in TV");
}

/* "Subsequent rays initialize on the first good gate in the previous ray",
 * and a new sweep starts afresh.  Two unfoldings in one list each follow
 * their own field.  Nyquist 10; values are constant along the ray. */
static void test_bb_rays(void)
{
    const struct {
        int sweep_ray;
        double a, b;            /* as measured; NAN = all bad */
        double want_a, want_b;
    } rays[] = {
        { 1,   8, -8,    8,  -8 },
        { 2,  -9,  9,   11, -11 },      /* 11 and -11, folded */
        { 3,  -7,  7,   13, -13 },
        { 4, NAN,  5,  NAN, -15 },
        { 5,  -5, -9,   15,  -9 },      /* -9 is nearest to -15 */
        { 1,  -9,  9,   -9,   9 },      /* next sweep */
    };
    struct solo_edit_stuff *seds = edcmd_reset_seds(WIN);
    guint i;
    int n, g;

    set_nyquist(10);
    edcmd_make_field(dgi, "TA", 100, 0);
    edcmd_make_field(dgi, "TB", 50, 1000);
    g_assert_true(edcmd_interpret(EDCMD_FER, "BB-unfolding in TA\n"
                                  "BB-unfolding in TB", &n));
    for (i = 0; i < G_N_ELEMENTS(rays); i++) {
        char what[80];

        g_snprintf(what, sizeof(what), "BB-unfolding two fields, ray %u", i + 1);
        seds->process_ray_count = i + 1;
        seds->sweep_ray_count = rays[i].sweep_ray;
        edcmd_fill(dgi, "TA", rays[i].a);
        edcmd_fill(dgi, "TB", rays[i].b);
        edcmd_perform(EDCMD_FER, n, i + 1 == G_N_ELEMENTS(rays));
        for (g = 0; g < ng; g += ng - 1) {
            n_fail += edcmd_expect(dgi, what, "TA", g, rays[i].want_a);
            n_fail += edcmd_expect(dgi, what, "TB", g, rays[i].want_b);
        }
    }
    seds->sweep_ray_count = 1;
}

static void test_bb_limits(void)
{
    /* 35 m/s does not fit a short at a scale of 1000: no wrap-around */
    edcmd_reset_seds(WIN);
    aim_ground(SUR, 90, 0);
    set_nyquist(10);
    edcmd_make_field(dgi, "TV", 1000, 0);
    edcmd_fill(dgi, "TV", -5);
    edcmd_set(dgi, "TV", 7, 9);
    run("BB-unfolding beyond the packing", "BB-use-local-wind\new-wind is 32",
        "BB-unfolding in TV");
    n_fail += edcmd_expect(dgi, "BB-unfolding beyond the packing", "TV", 0, NAN);
    n_fail += edcmd_expect(dgi, "BB-unfolding beyond the packing", "TV", 7, 29);
    /* nor may the wind itself wrap around */
    edcmd_fill(dgi, "TV", 9);
    run("BB-unfolding, wind beyond the packing", "ew-wind is 36",
        "BB-unfolding in TV");
    n_fail += edcmd_expect(dgi, "BB-unfolding, wind beyond the packing", "TV",
                           0, 29);

    edcmd_reset_seds(WIN);
    edcmd_make_field(dgi, "TV", 100, 0);
    run("BB-unfolding, all bad", NULL, "BB-unfolding in TV");
    n_fail += edcmd_expect(dgi, "BB-unfolding, all bad", "TV", 0, NAN);
    expect_refusal("BB-unfolding, no such field", NULL, "BB-unfolding in NOPE");

    edcmd_reset_seds(WIN);
    set_nyquist(0);
    edcmd_fill(dgi, "TV", 5);
    expect_refusal("BB-unfolding, no Nyquist velocity", NULL,
                   "BB-unfolding in TV");
    edcmd_reset_seds(WIN);
    run("BB-unfolding, only the typed Nyquist velocity",
        "nyquist-velocity is 10", "BB-unfolding in TV");
}

/* ---- remove-aircraft-motion ----------------------------------------------
 * A target at rest is seen moving at -(aircraft velocity . beam), so that
 * product is added, and the result folded back into +-Nyquist. */

static void test_ac_motion(void)
{
    const struct { const char *name; Attitude a; double gs, w; } rows[] = {
        { "level, tilt forward", { 0, 0, 0, 0, 90, 20 }, 130, 0 },
        { "level, tilt aft", { 200, 0, 0, 0, 30, -20 }, 130, 0 },
        { "drift", { 45, 8, 0, 0, 100, 18 }, 130, 0 },
        { "pitch and roll", { 300, -5, 3, -4, 210, -19 }, 120, 0 },
        { "climbing", { 120, 4, 6, 2, 10, 5 }, 110, 9 },
        { "vertical velocity missing", { 120, 4, 6, 2, 10, 5 }, 110, -999 },
    };
    const double nyq = 17.3, truth[] = { -16, -7.5, -.4, 0, 3.3, 16.5,
                                          0 /* the bad gate */ };
    guint i, p;
    int g, user;

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
      for (i = 0; i < G_N_ELEMENTS(rows); i++)
        for (user = 0; user < 2; user++) {
            double track = (rows[i].a.head + rows[i].a.drift) * D2R;
            Vec beam = aim_aircraft(rows[i].a), ac;
            char what[128];

            ac.e = rows[i].gs * sin(track);
            ac.n = rows[i].gs * cos(track);
            ac.u = rows[i].w == -999 ? 0 : rows[i].w;
            g_snprintf(what, sizeof(what), "remove-aircraft-motion, %s "
                       "(scale %g, bias %g%s)", rows[i].name, packs[p].scale,
                       packs[p].bias, user ? ", nyquist-velocity" : "");
            edcmd_reset_seds(WIN);
            set_nyquist(user ? 40 : nyq);
            dgi->dds->asib->ew_velocity = ac.e;
            dgi->dds->asib->ns_velocity = ac.n;
            dgi->dds->asib->vert_velocity = rows[i].w;
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            for (g = 0; g < ng; g++)
                edcmd_set(dgi, "TV", g, g % 7 == 6 ? NAN
                          : fold(truth[g % 7] - dot(ac, beam), nyq));
            if (user) edcmd_set_boundary(14, 100);
            run(what, user ? "nyquist-velocity is 17.3" : NULL,
                "remove-aircraft-motion in TV");
            for (g = 0; g < ng; g++) {
                double v = truth[g % 7], got = edcmd_get(dgi, "TV", g);
                if (user && (g < 14 || g > 100))
                    v = fold(v - dot(ac, beam), nyq);
                if (g % 7 == 6)
                    n_fail += edcmd_expect(dgi, what, "TV", g, NAN);
                else if (isnan(got)
                         || fabs(got - v) > 2.1 * edcmd_tol(dgi, "TV"))
                    FAIL("%s: gate %d is %g, expected %g", what, g, got, v);
            }
        }

    edcmd_reset_seds(WIN);
    expect_refusal("remove-aircraft-motion, no such field", NULL,
                   "remove-aircraft-motion in NOPE");
    set_nyquist(0);
    expect_refusal("remove-aircraft-motion, no Nyquist velocity", NULL,
                   "remove-aircraft-motion in TV");
}

/* ---- remove-storm-motion --------------------------------------------------
 * "subtracts the component of velocity contributed by the storm's motion where
 * the angle in degrees is the direction from which the wind is blowing". */

static void test_storm_motion(void)
{
    const Attitude att = { 30, 5, 2, 1, 250, 15 };
    const double truth[] = { -16, -7.5, -.4, 0, 3.3 };
    guint p;
    int k, g, d;
    static const struct { const char *name; int mode; double az, el; } aims[] = {
        { "PPI 0.5", SUR, 54, 0.5 }, { "PPI across", SUR, 144, 0.5 },
        { "PPI 19.5", SUR, 10, 19.5 }, { "PPI 60", SUR, 234, 60 },
        { "RHI", RHI, 54, 5 }, { "vertical", SUR, 54, 90 },
        { "aircraft", AIR, 0, 0 },
    };
    static const struct { double from, speed; } storms[] = {
        { 234, 11 }, { 10, 25.5 }, { 270, 0 },
    };

    for (p = 0; p < G_N_ELEMENTS(packs); p++)
      for (k = 0; k < (int)G_N_ELEMENTS(aims); k++)
        for (d = 0; d < (int)G_N_ELEMENTS(storms); d++) {
            Vec beam, storm;
            char what[128], fer[80];

            beam = aims[k].mode == AIR ? aim_aircraft(att)
                : aim_ground(aims[k].mode, aims[k].az, aims[k].el);
            storm.e = -storms[d].speed * sin(storms[d].from * D2R);
            storm.n = -storms[d].speed * cos(storms[d].from * D2R);
            storm.u = 0;
            g_snprintf(what, sizeof(what), "remove-storm-motion, %s, from %g "
                       "at %g (scale %g, bias %g)", aims[k].name,
                       storms[d].from, storms[d].speed, packs[p].scale,
                       packs[p].bias);
            g_snprintf(fer, sizeof(fer), "remove-storm-motion in TV of %g deg "
                       "%g mps", storms[d].from, storms[d].speed);
            edcmd_reset_seds(WIN);
            edcmd_make_field(dgi, "TV", packs[p].scale, packs[p].bias);
            for (g = 0; g < ng; g++)
                edcmd_set(dgi, "TV", g, g % 6 == 5 ? NAN : truth[g % 6]);
            edcmd_set_boundary(6, ng - 1);
            run(what, NULL, fer);
            for (g = 0; g < 12; g++) {
                double got = edcmd_get(dgi, "TV", g);
                double v = truth[g % 6 % 5] - (g < 6 ? 0 : dot(storm, beam));
                if (g % 6 == 5)
                    n_fail += edcmd_expect(dgi, what, "TV", g, NAN);
                else if (isnan(got)
                         || fabs(got - v) > 2.1 * edcmd_tol(dgi, "TV"))
                    FAIL("%s: gate %d is %g, expected %g", what, g, got, v);
            }
        }

    /* -32 - 11 does not fit a short at a scale of 1000 */
    edcmd_reset_seds(WIN);
    aim_ground(SUR, 0, 0);
    edcmd_make_field(dgi, "TV", 1000, 0);
    edcmd_fill(dgi, "TV", -32);
    run("remove-storm-motion beyond the packing", NULL,
        "remove-storm-motion in TV of 180 deg 11 mps");
    n_fail += edcmd_expect(dgi, "remove-storm-motion beyond the packing", "TV",
                           5, NAN);
    expect_refusal("remove-storm-motion, no such field", NULL,
                   "remove-storm-motion in NOPE of 180 deg 11 mps");
}

/* ---- the surface commands ------------------------------------------------- */

/* Range [m] at which a straight beam from height h [m] at elevation el [deg]
 * (< 0) meets a sphere of radius 6371 km. */
static double ground_range(double h, double el)
{
    double R = 6371.e3, s = sin(el * D2R), b = (R + h) * s;
    return -b - sqrt(b * b - h * (2 * R + h));
}

#define NONE -1
#define WHOLE -2
#define GROUND_HIT -3

static void test_surface(void)
{
    /* The beam is `bw` wide, so its lower edge meets the ground at
     * el - bw/2; removal starts surface-gate-shift gates from there. */
    const struct {
        const char *name, *once, *cmd;
        double alt, el, bw;     /* m, deg, deg (the header's beam width: 2) */
        int shift, want;
    } rows[] = {
        { "only-surface", NULL, "remove-only-surface",
          3000, -20, 2, -3, GROUND_HIT },
        { "only-surface, straight down", NULL, "remove-only-surface",
          3000, -88, 2, -3, GROUND_HIT },
        { "only-surface, 4 degree beam, shift 2",
          "optimal-beamwidth is 4 degrees\nsurface-gate-shift is 2 gates",
          "remove-only-surface", 3000, -20, 4, 2, GROUND_HIT },
        { "only-surface, shift beyond the first gate",
          "surface-gate-shift is -1000 gates", "remove-only-surface",
          3000, -20, 2, -1000, WHOLE },
        { "only-surface, shift beyond the last gate",
          "surface-gate-shift is 1000 gates", "remove-only-surface",
          3000, -20, 2, 1000, NONE },
        { "only-surface, ground out of range", NULL, "remove-only-surface",
          3000, -1, 2, -3, NONE },
        { "only-surface, beam up", NULL, "remove-only-surface",
          3000, 5, 2, -3, NONE },
        /* Near the horizontal from 1000 m the lower edge of the beam meets
         * the ground beyond the end of the ray: second-trip echo. */
        { "only-second-trip, near horizontal", NULL,
          "remove-only-second-trip-surface", 1000, -.2, 4, -3, WHOLE },
        { "only-second-trip, beam up", NULL,
          "remove-only-second-trip-surface", 1000, 20, 4, -3, NONE },
        { "only-second-trip, steep beam", NULL,
          "remove-only-second-trip-surface", 1000, -20, 4, -3, NONE },
        { "only-second-trip, high aircraft", NULL,
          "remove-only-second-trip-surface", 6000, -.2, 2, -3, NONE },
        { "only-second-trip, high aircraft, steep beam", NULL,
          "remove-only-second-trip-surface", 6000, -40, 2, -3, NONE },
    };
    const double r0 = dgi->dds->celvc->dist_cells[0];
    const double gs = dgi->dds->celvc->dist_cells[1] - r0;
    guint i;
    int g, pass;

    for (pass = 0; pass < 2; pass++)
      for (i = 0; i < G_N_ELEMENTS(rows); i++) {
        char what[100], fer[80];
        int first = rows[i].want == WHOLE ? 0 : ng, slack = 0, got;

        g_snprintf(what, sizeof(what), "surface: %s", rows[i].name);
        g_snprintf(fer, sizeof(fer), "%s in TV", rows[i].cmd);
        edcmd_reset_seds(WIN);
        aim_aircraft((Attitude){ 0, 0, 0, 0, 90 - rows[i].el, 0 });
        dgi->dds->asib->altitude_agl = rows[i].alt * .001;
        dgi->dds->radd->vert_beam_width = rows[i].once ? 2 : rows[i].bw;
        edcmd_make_field(dgi, "TV", 50, 1000);
        edcmd_fill(dgi, "TV", -3);
        if (rows[i].want == GROUND_HIT) {
            first = lround((ground_range(rows[i].alt, rows[i].el
                                         - rows[i].bw / 2) - r0) / gs)
                + rows[i].shift;
            slack = 1;          /* the command approximates the sphere */
        }
        run(what, rows[i].once, fer);
        for (got = 0; got < ng && !isnan(edcmd_get(dgi, "TV", got)); got++) ;
        if (abs(got - first) > slack)
            FAIL("%s: removed from gate %d, expected %d (of %d)", what, got,
                 first, ng);
        for (g = got; g < ng; g++)
            n_fail += edcmd_expect(dgi, what, "TV", g, NAN);
      }

    {
        static const char *cmds[] = { "remove-surface in NOPE",
                                      "remove-only-surface in NOPE" };
        for (i = 0; i < G_N_ELEMENTS(cmds); i++) {
            edcmd_reset_seds(WIN);
            aim_aircraft((Attitude){ 0, 0, 0, 0, 110, 0 });
            dgi->dds->asib->altitude_agl = 3;
            dgi->dds->radd->vert_beam_width = 2;
            expect_refusal(cmds[i], NULL, cmds[i]);
        }
    }
}

/* ALTERNATE_GECHO: the surface is where DBZ rises steeply (by default .08
 * dB/m) to above 30 dBZ.  The rise to 10 dBZ at gate 60 is not it. */
static void test_alternate_gecho(void)
{
    const char *what = "remove-only-surface, ALTERNATE_GECHO";
    guint p;
    int g;

    g_setenv("ALTERNATE_GECHO", "0", TRUE);
    for (p = 0; p < G_N_ELEMENTS(packs); p++) {
        edcmd_reset_seds(WIN);
        aim_aircraft((Attitude){ 0, 0, 0, 0, 110, 0 });
        dgi->dds->asib->altitude_agl = 3;
        dgi->dds->radd->vert_beam_width = 2;
        edcmd_make_field(dgi, "DBZ", packs[p].scale, packs[p].bias);
        edcmd_make_field(dgi, "TV", 100, 0);
        edcmd_fill(dgi, "TV", 1);
        for (g = 0; g < ng; g++)
            edcmd_set(dgi, "DBZ", g, g < 60 ? -40 : g < 100 ? 10 : 60);
        run(what, NULL, "remove-only-surface in TV");
        n_fail += edcmd_expect(dgi, what, "TV", 98, 1);
        n_fail += edcmd_expect(dgi, what, "TV", 100, NAN);
        n_fail += edcmd_expect(dgi, what, "TV", ng - 1, NAN);
    }
    g_unsetenv("ALTERNATE_GECHO");
}

/* ---- driver ------------------------------------------------------------- */

static void velocity_action(GtkWidget *main_window, gpointer user_data)
{
    (void)main_window;
    (void)user_data;
    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, NULL);
    g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
    ng = edcmd_ngates(dgi);
    g_assert_cmpint(ng, >, 160);
    return_sed_stuff()->sweep_ray_count = 1;

    test_bb_profiles();
    test_bb_const();
    test_bb_rays();
    test_bb_limits();
    test_ac_motion();
    test_storm_motion();
    test_surface();
    test_alternate_gecho();
    test_bb_average();

    if (n_fail)
        g_error("%d velocity command failures (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.cmdsvelocity",
                               velocity_action, NULL);
}
