/* test_radx_airborne_georef.c
 *
 * Issue #25: the Radx read path never filled several platform/descriptor
 * fields the editor relies on, so editor commands that use them misbehave on
 * airborne data.  On the N42RF-TM P-3 tail-radar sweep, read through Radx from
 * CfRadial-1, CfRadial-2 and DORADE, every ray must carry:
 *
 *   asib->altitude_agl                 (km; remove-surface geometry)
 *   asib->ew_horiz_wind / ns_horiz_wind / vert_wind
 *   asib->heading_change / pitch_change
 *   radd->vert_beam_width / horz_beam_width
 *   dds->cfac (tilt/rot_angle/pitch/drift/heading/roll corrections)
 *
 * and a platform vertical velocity that is not the raw Radx missing value
 * (-9999), which must become soloii's "absent" sentinel (-999).
 *
 * Expected values come from the file itself: the CfRadial files are read with
 * the netCDF C API.  For the DORADE fixture the test walks the file's own
 * blocks (RADD beam widths, CFAC corrections, one ASIB per ray); the in-tree
 * legacy parser is not usable as the oracle (this fixture was written by Radx).
 *
 * Every mismatch is reported; the test fails at the end if any were found.
 *
 * cwd = tests/fixtures.
 */

#include <gtk/gtk.h>
#include <math.h>
#include "nc_oracle.h"
#include <stdlib.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "test_app_runner.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

#define CF1_DIR     "airborne/cf1/"
#define CF1_FILE    "cfrad.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"
#define CF2_DIR     "airborne/cf2/"
#define CF2_FILE    "cfrad2.20220907_125318.857_to_20220907_125322.837_N42RF-TM_AIR.nc"
#define DORADE_DIR  "airborne/dorade/"
#define DORADE_FILE "swp.1220907125318.N42RF-TM.857.20.0_AIR_v2"

#define MISSING_NC     -9999.0f      /* Radx/CfRadial missing value */
#define ABSENT_SOLOII  -999.0f       /* soloii's "no value" sentinel */

static int n_fail;

#define CHECK(cond, ...) G_STMT_START { \
    if (!(cond)) { n_fail++; \
        g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
        g_printerr(__VA_ARGS__); g_printerr("\n"); } \
} G_STMT_END

/* ---- expectations ------------------------------------------------------- */

static float absent(float v)
{
    return (v <= -9990.0f) ? ABSENT_SOLOII : v;
}

/* Report the first mismatch of each quantity in full, then just count. */
static GHashTable *seen;

static void near_(const char *what, int ray, double got, double want,
                  double tol)
{
    int cnt;
    if (fabs(got - want) <= tol) return;
    n_fail++;
    if (!seen) seen = g_hash_table_new(g_str_hash, g_str_equal);
    cnt = GPOINTER_TO_INT(g_hash_table_lookup(seen, what)) + 1;
    g_hash_table_insert(seen, (gpointer)what, GINT_TO_POINTER(cnt));
    if (cnt == 1)
        g_printerr("FAIL ray %d %s = %g, expected %g\n", ray, what, got, want);
}

struct expect {
    float *agl, *ew, *ns, *vw, *vv, *hcr, *pcr;      /* per ray */
    float tilt_c, rot_c, pitch_c, drift_c, head_c, roll_c;
    float bw_v, bw_h;
    int have_agl, have_ew, have_ns, have_vw, have_vv, have_hcr, have_pcr;
};

static void check_ray(struct dd_general_info *dgi, int ray, struct expect *e)
{
    struct platform_i *a = dgi->dds->asib;
    struct correction_d *c = dgi->dds->cfac;

    if (e->have_agl)
        near_("asib->altitude_agl (km)", ray, a->altitude_agl,
              e->agl[ray] * 0.001, 1e-3);
    if (e->have_ew)
        near_("asib->ew_horiz_wind", ray, a->ew_horiz_wind,
              absent(e->ew[ray]), 1e-3);
    if (e->have_ns)
        near_("asib->ns_horiz_wind", ray, a->ns_horiz_wind,
              absent(e->ns[ray]), 1e-3);
    if (e->have_vw)
        near_("asib->vert_wind", ray, a->vert_wind, absent(e->vw[ray]), 1e-3);
    if (e->have_hcr)
        near_("asib->heading_change", ray, a->heading_change,
              absent(e->hcr[ray]), 1e-3);
    if (e->have_pcr)
        near_("asib->pitch_change", ray, a->pitch_change,
              absent(e->pcr[ray]), 1e-3);
    if (e->have_vv) {
        CHECK(a->vert_velocity != MISSING_NC,
              "ray %d asib->vert_velocity is the raw Radx missing value %g",
              ray, a->vert_velocity);
        near_("asib->vert_velocity", ray, a->vert_velocity,
              absent(e->vv[ray]), 1e-3);
    }
    near_("cfac->tilt_corr", ray, c->tilt_corr, e->tilt_c, 1e-4);
    near_("cfac->rot_angle_corr", ray, c->rot_angle_corr, e->rot_c, 1e-4);
    near_("cfac->pitch_corr", ray, c->pitch_corr, e->pitch_c, 1e-4);
    near_("cfac->drift_corr", ray, c->drift_corr, e->drift_c, 1e-4);
    near_("cfac->heading_corr", ray, c->heading_corr, e->head_c, 1e-4);
    near_("cfac->roll_corr", ray, c->roll_corr, e->roll_c, 1e-4);
    near_("radd->vert_beam_width", ray, dgi->dds->radd->vert_beam_width,
          e->bw_v, 1e-4);
    near_("radd->horz_beam_width", ray, dgi->dds->radd->horz_beam_width,
          e->bw_h, 1e-4);
}

static void cfradial_subtest(const char *label, int win, const char *dir,
                             const char *file)
{
    if (seen) g_hash_table_remove_all(seen);
    struct expect e;
    struct dd_general_info *dgi;
    char path[512];
    int n, nr = 0, r, before = n_fail;
    float one[1];

    g_snprintf(path, sizeof(path), "%s%s", dir, file);
    n = nco_nrays(path);
    g_assert_cmpint(n, >, 10);

    memset(&e, 0, sizeof(e));
    e.agl = g_new0(float, n);  e.ew = g_new0(float, n);
    e.ns = g_new0(float, n);   e.vw = g_new0(float, n);
    e.vv = g_new0(float, n);   e.hcr = g_new0(float, n);
    e.pcr = g_new0(float, n);
    e.have_agl = nco_series(path, "altitude_agl", n, e.agl);
    e.have_ew = nco_series(path, "eastward_wind", n, e.ew);
    e.have_ns = nco_series(path, "northward_wind", n, e.ns);
    e.have_vw = nco_series(path, "vertical_wind", n, e.vw);
    e.have_vv = nco_series(path, "vertical_velocity", n, e.vv);
    e.have_hcr = nco_series(path, "heading_change_rate", n, e.hcr);
    e.have_pcr = nco_series(path, "pitch_change_rate", n, e.pcr);
    g_assert_true(e.have_agl);
    g_assert_true(nco_series(path, "tilt_correction", 1, one));      e.tilt_c = one[0];
    g_assert_true(nco_series(path, "rotation_correction", 1, one));  e.rot_c = one[0];
    g_assert_true(nco_series(path, "pitch_correction", 1, one));     e.pitch_c = one[0];
    g_assert_true(nco_series(path, "drift_correction", 1, one));     e.drift_c = one[0];
    g_assert_true(nco_series(path, "heading_correction", 1, one));   e.head_c = one[0];
    g_assert_true(nco_series(path, "roll_correction", 1, one));      e.roll_c = one[0];
    g_assert_true(nco_series(path, "radar_beam_width_v", 1, one));   e.bw_v = one[0];
    g_assert_true(nco_series(path, "radar_beam_width_h", 1, one));   e.bw_h = one[0];

    /* the fixture really does carry the non-trivial values the bug dropped */
    CHECK(fabs(e.agl[0] - 3160.) < 20., "fixture AGL %g not ~3160 m", e.agl[0]);
    CHECK(e.pitch_c != 0.f && e.drift_c != 0.f, "fixture has trivial corrections?");
    CHECK(e.bw_v > 0.f, "fixture beam width %g", e.bw_v);

    dgi = dd_window_dgi(win);
    g_strlcpy(dgi->directory_name, dir, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;         /* force the Radx backend */
    nr = dd_absorb_header_info(dgi);
    CHECK(nr == n, "%s: %d rays read, file has %d", label, nr, n);
    for (r = 0; r < nr && r < n; r++) {
        if (dd_absorb_ray_info(dgi) < 1) break;
        check_ray(dgi, r, &e);
    }
    g_printerr("[%s] %d rays checked, %d failures\n", label, r, n_fail - before);
    g_free(e.agl); g_free(e.ew); g_free(e.ns); g_free(e.vw);
    g_free(e.vv); g_free(e.hcr); g_free(e.pcr);
}

/* ---- DORADE oracle: walk the file's own blocks -------------------------- */

/* A DORADE file is a sequence of (4-char tag, big-endian int32 length, ...)
 * blocks.  Pull RADD's beam widths, CFAC's corrections and every ASIB. */

static guint32 be32(const guchar *p)
{
    return ((guint32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static float befl(const guchar *p)
{
    guint32 u = be32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

struct dorade_truth {
    float hbw, vbw;                 /* RADD */
    float corr[16];                 /* CFAC, struct order */
    int nasib;
    float asib[4096][18];           /* ASIB floats, struct order */
};

static int dorade_walk(const char *path, struct dorade_truth *t)
{
    gchar *buf = NULL;
    gsize len = 0, pos = 0;
    int i, have_radd = 0, have_cfac = 0;

    if (!g_file_get_contents(path, &buf, &len, NULL)) return 0;
    memset(t, 0, sizeof(*t));
    while (pos + 8 <= len) {
        const guchar *b = (const guchar *)buf + pos;
        guint32 bl = be32(b + 4);
        if (bl < 8 || pos + bl > len) break;
        if (!memcmp(b, "RADD", 4) && bl >= 48) {
            t->hbw = befl(b + 8 + 8 + 24);
            t->vbw = befl(b + 8 + 8 + 28);
            have_radd = 1;
        } else if (!memcmp(b, "CFAC", 4) && bl >= 8 + 16 * 4) {
            for (i = 0; i < 16; i++) t->corr[i] = befl(b + 8 + 4 * i);
            have_cfac = 1;
        } else if (!memcmp(b, "ASIB", 4) && bl >= 8 + 18 * 4 &&
                   t->nasib < 4096) {
            for (i = 0; i < 18; i++)
                t->asib[t->nasib][i] = befl(b + 8 + 4 * i);
            t->nasib++;
        }
        pos += bl;
    }
    g_free(buf);
    return have_radd && have_cfac && t->nasib > 0;
}

/* DORADE: expectations from the file's own RADD/CFAC/ASIB blocks. */
static void dorade_subtest(void)
{
    static struct dorade_truth t;
    struct dd_general_info *dgi;
    int n, r, ok;
    char path[512];

    if (seen) g_hash_table_remove_all(seen);
    g_snprintf(path, sizeof(path), "%s%s", DORADE_DIR, DORADE_FILE);
    ok = dorade_walk(path, &t);
    g_assert_true(ok);
    /* the fixture really does carry the non-trivial values */
    CHECK(fabs(t.asib[0][3] - 3.16) < 0.02, "fixture AGL %g km", t.asib[0][3]);
    CHECK(t.corr[12] != 0.f && t.corr[13] != 0.f,
          "fixture has trivial corrections?");

    dgi = dd_window_dgi(4);
    g_strlcpy(dgi->directory_name, DORADE_DIR, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, DORADE_FILE, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;         /* force the Radx backend */
    n = dd_absorb_header_info(dgi);
    CHECK(n == t.nasib, "dorade: %d rays read, file has %d ASIB", n, t.nasib);

    for (r = 0; r < n && r < t.nasib; r++) {
        struct platform_i *a;
        struct correction_d *c;
        float *f = t.asib[r];
        if (dd_absorb_ray_info(dgi) < 1) break;
        a = dgi->dds->asib;
        c = dgi->dds->cfac;
        /* ASIB float order: lon lat msl agl ewv nsv vv head roll pitch drift
         *                   rot tilt ew_wind ns_wind vert_wind hdg_chg ptch_chg */
        near_("asib->altitude_agl", r, a->altitude_agl, f[3], 1e-3);
        near_("asib->ew_horiz_wind", r, a->ew_horiz_wind, f[13], 1e-3);
        near_("asib->ns_horiz_wind", r, a->ns_horiz_wind, f[14], 1e-3);
        near_("asib->vert_wind", r, a->vert_wind, f[15], 1e-3);
        near_("asib->heading_change", r, a->heading_change, f[16], 1e-3);
        near_("asib->pitch_change", r, a->pitch_change, f[17], 1e-3);
        CHECK(a->vert_velocity != MISSING_NC,
              "ray %d asib->vert_velocity is the raw Radx missing value", r);
        near_("asib->vert_velocity", r, a->vert_velocity, f[6], 1e-3);
        /* CFAC order: az el range lon lat palt alt ewv nsv vv head roll
         *             pitch drift rot tilt */
        near_("cfac->heading_corr", r, c->heading_corr, t.corr[10], 1e-4);
        near_("cfac->roll_corr", r, c->roll_corr, t.corr[11], 1e-4);
        near_("cfac->pitch_corr", r, c->pitch_corr, t.corr[12], 1e-4);
        near_("cfac->drift_corr", r, c->drift_corr, t.corr[13], 1e-4);
        near_("cfac->rot_angle_corr", r, c->rot_angle_corr, t.corr[14], 1e-4);
        near_("cfac->tilt_corr", r, c->tilt_corr, t.corr[15], 1e-4);
        near_("radd->vert_beam_width", r, dgi->dds->radd->vert_beam_width,
              t.vbw, 1e-4);
        near_("radd->horz_beam_width", r, dgi->dds->radd->horz_beam_width,
              t.hbw, 1e-4);
    }
    g_printerr("[dorade] %d rays checked, %d failures\n", r, n_fail);
}

static void georef_action(GtkWidget *main_window, gpointer user_data)
{
    (void)main_window;
    (void)user_data;

    g_printerr("--- cf1 ---\n");
    cfradial_subtest("cf1", 2, CF1_DIR, CF1_FILE);
    g_printerr("--- cf2 ---\n");
    cfradial_subtest("cf2", 3, CF2_DIR, CF2_FILE);
    g_printerr("--- dorade ---\n");
    dorade_subtest();

    if (n_fail)
        g_error("%d georef/descriptor mismatches (see FAIL lines)", n_fail);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);
    return test_app_runner_run("org.lrose.soloiv.test.airbornegeoref",
                               georef_action, NULL);
}
