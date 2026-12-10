/* test_remove_surface_no_agl.c
 *
 * Issue #25 follow-on: remove-surface on airborne data whose file carries no
 * altitude above ground level.
 *
 * The Radx reader falls back to the MSL altitude when AGL is missing (as the
 * soloii generic readers do) and flags it in dgi->rio_agl_missing. The
 * surface is then computed from MSL altitude -- a silent approximation unless
 * the user is told. remove-surface must:
 *
 *   - use the MSL altitude (not 0: a gate-0 wipe was the original bug), and
 *   - say so once, in a message the user sees (gs_complaints is not shown
 *     when an edit succeeds).
 *
 * The fixture is a private copy of the airborne CfRadial-1 sweep with its
 * altitude_agl variable renamed away (nc_rename_var), so the reader sees no
 * AGL.
 */

#include <gtk/gtk.h>
#include <math.h>
#include <netcdf.h>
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
#include <glib/gstdio.h>
#include <unistd.h>
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define CF1_FILE "cfrad.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"
#define WIN 4
#define GOOD_VAL 1234

static char *tmpdir;

/* Text of every "SoloIV Message" popup, which are then closed. */
static gchar *collect_messages(void)
{
    GString *out = g_string_new("");
    GListModel *tl = gtk_window_get_toplevels();
    guint i, n = g_list_model_get_n_items(tl);
    GPtrArray *kill = g_ptr_array_new();

    for (i = 0; i < n; i++) {
        GtkWindow *w = g_list_model_get_item(tl, i);
        const char *t = gtk_window_get_title(w);
        if (t && !strcmp(t, "SoloIV Message")) {
            GtkWidget *c;
            for (c = gtk_widget_get_first_child(gtk_window_get_child(w)); c;
                 c = gtk_widget_get_next_sibling(c))
                if (GTK_IS_LABEL(c))
                    g_string_append_printf(out, "[%s] ",
                                           gtk_label_get_text(GTK_LABEL(c)));
            g_ptr_array_add(kill, w);
        }
        g_object_unref(w);
    }
    for (i = 0; i < kill->len; i++)
        gtk_window_destroy(g_ptr_array_index(kill, i));
    g_ptr_array_free(kill, TRUE);
    return g_string_free(out, FALSE);
}

static void hide_agl(const char *path)
{
    int ncid, vid;
    g_assert_cmpint(nc_open(path, NC_WRITE, &ncid), ==, NC_NOERR);
    g_assert_cmpint(nc_redef(ncid), ==, NC_NOERR);
    g_assert_cmpint(nc_inq_varid(ncid, "altitude_agl", &vid), ==, NC_NOERR);
    g_assert_cmpint(nc_rename_var(ncid, vid, "not_altitude_agl"), ==,
                    NC_NOERR);
    g_assert_cmpint(nc_close(ncid), ==, NC_NOERR);
}

static int count_substr(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle))
        n++;
    return n;
}

static void no_agl_action(GtkWidget *main_window, gpointer user_data)
{
    struct dd_general_info *dgi;
    struct solo_edit_stuff *seds;
    float *msl, vbw[1];
    int nrays, r, ii, nc, ray_down = -1, expect_first, nmsg;
    short *ss, bad = 0;
    gchar *msgs;

    (void)main_window;
    (void)user_data;

    nrays = nco_nrays(CF1_FILE);
    g_assert_cmpint(nrays, >, 10);
    msl = g_new0(float, nrays);
    g_assert_true(nco_series(CF1_FILE, "altitude", nrays, msl));
    g_assert_true(nco_series(CF1_FILE, "radar_beam_width_v", 1, vbw));

    dgi = edcmd_load_sweep(WIN, "./", CF1_FILE, CFRADIAL_FMT, &nrays);
    g_assert_true(dgi->rio_agl_missing);
    seds = edcmd_reset_seds(WIN);

    for (r = 0; r < nrays; r++) {
        g_assert_cmpint(edcmd_next_ray(dgi), >=, 1);
        if (dgi->dds->ra->elevation < -0.3) { ray_down = r; break; }
    }
    g_assert_cmpint(ray_down, >=, 0);

    /* AGL falls back to MSL altitude, in km */
    g_assert_cmpfloat(fabs(dgi->dds->asib->altitude_agl -
                           msl[ray_down] / 1000.), <, 1e-3);

    edcmd_reset_seds(WIN);
    seds->sweep_ray_count = 1;      /* first ray of the sweep: notice once */
    expect_first = edcmd_expected_surface_gate(dgi, msl[ray_down], vbw[0],
                                               seds->surface_gate_shift);
    g_assert_cmpint(expect_first, >, 5);        /* not a gate-0 wipe */

    nc = edcmd_ngates(dgi);
    ss = edcmd_field_data(dgi, "DBZ", &bad);
    g_assert_nonnull(ss);
    for (ii = 0; ii < nc; ii++) ss[ii] = GOOD_VAL;

    g_free(collect_messages());
    g_assert_true(edcmd_run(EDCMD_FER, "remove-surface in DBZ"));
    test_app_runner_pump(10);

    for (ii = 0; ii < expect_first; ii++)
        if (ss[ii] != GOOD_VAL)
            g_error("gate %d removed; with MSL altitude the first removed "
                    "gate is %d", ii, expect_first);
    for (ii = expect_first; ii < nc; ii++)
        g_assert_cmpint(ss[ii], ==, bad);

    msgs = collect_messages();
    nmsg = count_substr(msgs, "no altitude above ground level");
    if (nmsg != 1)
        g_error("expected one AGL-missing notice, got %d: %s", nmsg, msgs);
    g_free(msgs);
    g_free(msl);
}

int main(int argc, char *argv[])
{
    char *path;

    g_test_init(&argc, &argv, NULL);
    {
        const char *fx = g_getenv("SOLOIV_FIXTURE_DIR");
        gchar *src = g_build_filename(fx ? fx : SOLOIV_FIXTURE_DIR,
                                      "airborne", "cf1", CF1_FILE, NULL);
        gchar *buf = NULL;
        gsize len = 0;
        tmpdir = g_dir_make_tmp("soloiv_noagl_XXXXXX", NULL);
        g_assert_nonnull(tmpdir);
        path = g_build_filename(tmpdir, CF1_FILE, NULL);
        g_assert_true(g_file_get_contents(src, &buf, &len, NULL));
        g_assert_true(g_file_set_contents(path, buf, len, NULL));
        g_free(buf);
        g_free(src);
    }
    hide_agl(path);
    g_free(path);
    g_assert_cmpint(g_chdir(tmpdir), ==, 0);
    return test_app_runner_run("org.lrose.soloiv.test.removesurfacenoagl",
                               no_agl_action, NULL);
}
