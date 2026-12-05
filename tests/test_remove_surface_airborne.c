/* test_remove_surface_airborne.c
 *
 * Issue #25: remove-surface deleted every downward-pointing ray from gate 0 on
 * airborne CfRadial data.
 *
 * se_ac_surface_tweak intersects the beam with the ground using the aircraft's
 * altitude above ground (asib->altitude_agl) and the vertical beam width
 * (radd->vert_beam_width).  The Radx read path never filled either, so the
 * intersection collapsed onto the aircraft and gate 0.
 *
 * On the N42RF-TM tail-radar CfRadial-2 fixture this test finds a downward
 * ray, computes the expected first removed gate from the closed-form geometry
 * in se_ac_surface_tweak using the FILE's AGL and beam width (read with the
 * netCDF API, independent of the reader), runs the text command
 * "remove-surface in DBZ", and requires:
 *
 *   - gates before the expected first gate are untouched,
 *   - gates from it to the end of the ray are bad.
 *
 * Geometry (non-"only" form, default surface_gate_shift = -3):
 *   alt      = AGL [m]
 *   half_vbw = 0.5 * beam width [rad]
 *   elev'    = ray elevation [rad] - half_vbw
 *   range1   = (-alt / sin(elev')) * (1 + alt / (2 R tan^2(elev')))
 *              (R = earth radius at the radar latitude [m])
 *   first    = max(0, gate_of(range1) + surface_gate_shift)
 *
 * An upward-pointing ray (elevation > +0.1 rad) must be left alone by
 * remove-only-surface.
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

#define GOOD_VAL 1234

/* Fill every gate of DBZ with a known good value; returns the bad flag. */
static short fill_field(struct dd_general_info *dgi, short **ss)
{
    short bad = 0;
    int ii, nc = edcmd_ngates(dgi);
    *ss = edcmd_field_data(dgi, "DBZ", &bad);
    g_assert_nonnull(*ss);
    g_assert_cmpint(GOOD_VAL, !=, bad);
    for (ii = 0; ii < nc; ii++) (*ss)[ii] = GOOD_VAL;
    return bad;
}

static void surface_action(GtkWidget *main_window, gpointer user_data)
{
    struct dd_general_info *dgi;
    struct solo_edit_stuff *seds;
    char path[512];
    float *agl, vbw[1];
    int nrays, nfile, r, nc, ii, ray_down = -1, ray_up = -1;
    short *ss, bad;

    (void)main_window;
    (void)user_data;

    /* --- expectations from the file --- */
    g_snprintf(path, sizeof(path), "%s%s", CF2_DIR, CF2_FILE);
    nfile = nco_nrays(path);
    g_assert_cmpint(nfile, >, 10);
    agl = g_new0(float, nfile);
    g_assert_true(nco_series(path, "altitude_agl", nfile, agl));
    g_assert_true(nco_series(path, "radar_beam_width_v", 1, vbw));
    g_assert_cmpfloat(vbw[0], >, 0.1);

    dgi = edcmd_load_sweep(WIN, CF2_DIR, CF2_FILE, CFRADIAL_FMT, &nrays);
    g_assert_cmpint(nrays, ==, nfile);
    g_assert_cmpint(dgi->dds->radd->scan_mode, ==, AIR);
    seds = edcmd_reset_seds(WIN);   /* before the first ray: sizes the masks */

    /* --- downward ray: remove-surface --- */
    for (r = 0; r < nrays; r++) {
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        if (ray_down < 0 && dgi->dds->ra->elevation < -0.3)
            { ray_down = r; break; }
    }
    g_assert_cmpint(ray_down, >=, 0);   /* the sweep has a downward-pointing ray */
    {
        double alt = agl[ray_down];                 /* m, from the file */
        double elev = dgi->dds->ra->elevation;       /* rad */
        double half_vbw = 0.5 * vbw[0] * M_PI / 180.;
        double earthr = dd_earthr(dd_latitude(dgi)) * 1000.;
        double e2 = elev - half_vbw, t = tan(e2), range1, maxr;
        int first, expect_first;

        edcmd_reset_seds(WIN);
        nc = edcmd_ngates(dgi);
        maxr = dgi->dds->celvc->dist_cells[dgi->clip_gate];
        range1 = (-alt / sin(e2)) * (1. + alt / (2. * earthr * t * t));
        g_assert_cmpfloat(range1, >, 0);
        g_assert_cmpfloat(range1, <, maxr);          /* ground is in range */
        first = dd_cell_num(dgi->dds, 0, range1);
        expect_first = first + seds->surface_gate_shift;   /* default -3 */
        if (expect_first < 0) expect_first = 0;
        g_message("[remove_surface] ray %d elev %.3f rad agl %.1f m: range1 "
                  "%.1f m -> gate %d, first removed gate %d of %d",
                  ray_down, elev, alt, range1, first, expect_first, nc);
        g_assert_cmpint(expect_first, >, 5);   /* not a gate-0 wipe */
        g_assert_cmpint(expect_first, <, nc - 1);

        bad = fill_field(dgi, &ss);
        g_assert_true(edcmd_run(EDCMD_FER, "remove-surface in DBZ"));

        for (ii = 0; ii < expect_first; ii++)
            if (ss[ii] != GOOD_VAL)
                g_error("gate %d removed, but the first gate to remove is %d "
                        "(a wipe from gate 0 means AGL/beam width were not "
                        "read from the file)", ii, expect_first);
        for (ii = expect_first; ii < nc; ii++)
            if (ss[ii] != bad)
                g_error("gate %d (at/after surface gate %d) not removed", ii,
                        expect_first);
    }

    /* --- upward ray: remove-only-surface must not touch it --- */
    for (; r < nrays; r++) {
        if (dgi->dds->ra->elevation > 0.1) { ray_up = r; break; }
        if (edcmd_next_ray(dgi) < 1) break;
    }
    g_assert_cmpint(ray_up, >=, 0);
    edcmd_reset_seds(WIN);
    bad = fill_field(dgi, &ss);
    nc = edcmd_ngates(dgi);
    g_assert_true(edcmd_run(EDCMD_FER, "remove-only-surface in DBZ"));
    for (ii = 0; ii < nc; ii++)
        if (ss[ii] != GOOD_VAL)
            g_error("upward ray %d (elev %.3f rad): gate %d changed by "
                    "remove-only-surface", ray_up, dgi->dds->ra->elevation, ii);
    (void)bad;
    g_free(agl);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.removesurface",
                               surface_action, NULL);
}
