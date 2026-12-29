/* test_cmds_header_value.c
 *
 * Command audit: header-value. Every name in the command's help list is
 * edited through the real "OK Do It!" on a private copy of each fixture
 * (CfRadial-1, CfRadial-2 and DORADE; ground, airborne and ship radar) and
 * must then be in the file, while
 *
 *   - every other header value of every ray, the correction factors and the
 *     field data are bit for bit as before,
 *   - in a CfRadial file every netCDF variable but the edited ones too,
 *   - in a volume no other sweep changes,
 *   - a value the file has no place for gives the user a message.
 *
 * Read back with the Radx reader, plus netCDF (CfRadial) or the legacy
 * soloii reader (DORADE), neither of which shares code with the writer.
 *
 * The app shows one directory per process, so main() runs itself once per
 * data set. cwd = tests/fixtures.
 */

#include <fcntl.h>
#include <math.h>
#include "dd_files.h"
#include "test_edit_gui.h"
#include "test_edit_nc.h"
#include "edit_cmd_helpers.h"

extern GString *gs_complaints;

/* ---- everything header-value can change, for one ray ---- */

enum { V_NYQ, V_FIXED, V_RANGE0, V_SPACING, V_SCAN, V_IPP1, V_IPP2, V_TILT,
       V_ROT, V_EL, V_AZ, V_LAT, V_LON, V_ALT, V_AGL, V_N };

static const char *v_name[V_N] = {
    "nyquist", "fixed angle", "first range", "spacing", "scan mode", "ipp1",
    "ipp2", "tilt", "rotation", "elevation", "azimuth", "latitude",
    "longitude", "altitude", "agl altitude" };

typedef struct {
    int nrays, ncells;
    double *v;                       /* nrays * V_N */
    struct correction_d cfac;
    float *dbz;
} Snap;

static const char *g_ds;             /* data set, e.g. "ground/cf1" */
static char *g_tmp, *g_file, *g_path;
static gchar *g_bytes;               /* the pristine file */
static gsize g_nbytes;

static void forget_reads(void)
{
    int w;
    for (w = 0; w < 10; w++) rio_invalidate_read(dd_window_dgi(w));
}

static void restore_file(void)
{
    g_assert_true(g_file_set_contents(g_path, g_bytes, g_nbytes, NULL));
    forget_reads();
}

static void snap_free(Snap *s)
{
    if (!s) return;
    g_free(s->v);
    g_free(s->dbz);
    g_free(s);
}

static Snap *snap(int sweep, gboolean legacy)
{
    struct dd_general_info *dgi = dd_window_dgi(legacy ? 7 : TEG_SCRATCH_WIN);
    gchar *dir = g_strdup_printf("%s/", g_tmp);
    Snap *s = g_new0(Snap, 1);
    DDS_PTR dds;
    int r, n = 0, fn, nc;

    if (legacy) {
        if (dgi->in_swp_fid > 0) close(dgi->in_swp_fid);
        dgi->in_swp_fid = open(g_path, O_RDONLY);
        g_assert_cmpint(dgi->in_swp_fid, >, 0);
    } else {
        if (sweep == 0) rio_invalidate_read(dgi);   /* the file may be new */
        dgi->rio_req_sweep = sweep;
    }
    edcmd_load_sweep(legacy ? 7 : TEG_SCRATCH_WIN, dir, g_file,
                     legacy ? DORADE_FMT : CFRADIAL_FMT, &n);
    g_free(dir);
    dds = dgi->dds;
    if (legacy) n = dds->swib->num_rays;
    g_assert_cmpint(n, >, 0);
    s->nrays = n;
    s->ncells = nc = dds->celv->number_cells;
    s->v = g_new0(double, (gsize)n * V_N);
    s->dbz = g_new0(float, (gsize)n * nc);
    s->cfac = *dds->cfac;
    fn = dd_find_field(dgi, "DBZ");
    if (fn < 0) fn = 0;
    for (r = 0; r < n; r++) {
        double *v = s->v + r * V_N;
        int f = fn, g1 = 1, m = nc;
        float bad;
        if (dd_absorb_ray_info(dgi) < 1) break;
        v[V_NYQ] = dds->radd->eff_unamb_vel;
        v[V_FIXED] = dds->swib->fixed_angle;
        v[V_RANGE0] = dds->celv->dist_cells[0];
        v[V_SPACING] = ((double)dds->celv->dist_cells[nc - 1] -
                        dds->celv->dist_cells[0]) / (nc - 1);
        v[V_SCAN] = dds->radd->scan_mode;
        v[V_IPP1] = dds->radd->interpulse_per1;
        v[V_IPP2] = dds->radd->interpulse_per2;
        v[V_TILT] = dds->asib->tilt;
        v[V_ROT] = dds->asib->rotation_angle;
        v[V_EL] = dds->ryib->elevation;
        v[V_AZ] = dds->ryib->azimuth;
        v[V_LAT] = dds->asib->latitude;
        v[V_LON] = dds->asib->longitude;
        v[V_ALT] = dds->asib->altitude_msl;
        v[V_AGL] = dds->asib->altitude_agl;
        dd_givfld(dgi, &f, &g1, &m, s->dbz + (gsize)r * nc, &bad);
    }
    s->nrays = r;
    return s;
}

/* `mask` : members allowed to differ (checked separately). */
static void same_but(const char *what, const Snap *a, const Snap *b, int mask)
{
    int r, i;
    if (a->nrays != b->nrays || a->ncells != b->ncells) {
        TEG_CHECK(FALSE, "[%s] %s: %d x %d became %d x %d", g_ds, what,
                  a->nrays, a->ncells, b->nrays, b->ncells);
        return;
    }
    for (i = 0; i < V_N; i++) {
        if (mask & (1 << i)) continue;
        for (r = 0; r < a->nrays; r++) {
            double x = a->v[r * V_N + i], y = b->v[r * V_N + i];
            /* the spacing comes from rounded ranges */
            if (i == V_SPACING ? fabs(x - y) > 1e-3 : x != y) {
                TEG_CHECK(FALSE, "[%s] %s: %s of ray %d changed from %.7g to"
                          " %.7g", g_ds, what, v_name[i], r, x, y);
                break;
            }
        }
    }
    TEG_CHECK(!memcmp(&a->cfac, &b->cfac, sizeof(a->cfac)),
              "[%s] %s: the correction factors changed", g_ds, what);
    TEG_CHECK(!memcmp(a->dbz, b->dbz,
                      sizeof(float) * (gsize)a->nrays * a->ncells),
              "[%s] %s: field data changed", g_ds, what);
}

/* ---- the rows ---- */

enum { SET, ADD, ADD360, MINUS180, MSL_PLUS };

typedef struct {
    const char *text;                /* after "header-value " */
    int var, how;
    double val;
    double tol;
    const char *nc;                  /* CfRadial variable */
    double nc_factor;                /* its unit per dgi unit */
    const char *also;                /* others allowed to change */
    int batch;                       /* rows edited in one Do It */
} Row;

static const Row rows[] = {
 { "nyquist-velocity is 23.45 meters-per-second", V_NYQ, SET, 23.45, 1e-4,
   "nyquist_velocity", 1, "", 0 },
 { "fixed-angle is 12.3456 degrees", V_FIXED, SET, 12.3456, 1e-3,
   "fixed_angle|sweep_fixed_angle", 1, "", 0 },
 { "range-to-first-cell is 1123.456 meters", V_RANGE0, SET, 1123.456, 1e-2,
   "ray_start_range|start_range", 1, "range", 0 },
 { "cell-spacing is 156.7 meters", V_SPACING, SET, 156.7, 1e-3,
   "ray_gate_spacing|gate_spacing", 1, "range", 1 },
 { "rotation-angle is 181.5 degrees", V_ROT, SET, 181.5, 1e-4,
   "rotation", 1, "", 0 },
 { "tilt-angle 3.25 degrees", V_TILT, SET, 3.25, 1e-4, "tilt", 1, "", 1 },
 { "elevation-angle 8.5 degrees", V_EL, SET, 8.5, 1e-4, "elevation", 1, "", 0 },
 { "latitude 39.7867 degrees", V_LAT, SET, 39.7867, 1e-5, "latitude", 1, "", 0 },
 { "longitude -104.5458 degrees", V_LON, SET, -104.5458, 1e-5,
   "longitude", 1, "", 1 },
 { "altitude 1.7102 km.", V_ALT, SET, 1.7102, 1e-6, "altitude", 1000, "", 1 },
 { "agl-altitude 1.5102 km.", V_AGL, SET, 1.5102, 1e-6,
   "altitude_agl", 1000, "", 1 },
 { "msl-into-agl-corr 0.25 km.", V_AGL, MSL_PLUS, 0.25, 1e-6,
   "altitude_agl", 1000, "", 2 },
 { "corr-elevation by 5. degrees", V_EL, ADD360, 5., 1e-4,
   "elevation", 1, "", 1 },
 { "corr-azimuth by 5. degrees", V_AZ, ADD360, 5., 1e-4, "azimuth", 1, "", 1 },
 { "corr-rot-angle by 5. degrees", V_ROT, ADD360, 5., 1e-4,
   "rotation", 1, "", 2 },
 { "diddle-elevation 0.", V_EL, MINUS180, 0., 1e-4, "elevation", 1, "", 2 },
 { "ipp1 is 1.1 milliseconds", V_IPP1, SET, 1.1, 1e-6, "prt", 1e-3,
   "prt_ratio", 0 },
 { "ipp2 is 0.9 milliseconds", V_IPP2, SET, 0.9, 1e-6, NULL, 1,
   "prt_ratio", 1 },
 { "scan-mode is 2", V_SCAN, SET, 2, 0, NULL, 1, "sweep_mode", 2 }
};

static double deg360(double d)
{
    while (d < 0) d += 360;
    while (d >= 360) d -= 360;
    return d;
}

static double wanted(const Row *row, const Snap *before, int r)
{
    const double *v = before->v + r * V_N;
    switch (row->how) {
    case ADD360:   return deg360(v[row->var] + row->val);
    case MINUS180: return deg360(180. - v[V_EL]);
    case MSL_PLUS: return v[V_ALT] + before->cfac.pressure_alt_corr + row->val;
    default:       return row->val;
    }
}

static void check_value(const char *via, const Row *row, const Snap *before,
                        const Snap *after)
{
    int r;
    for (r = 0; r < after->nrays && r < before->nrays; r++) {
        double want = wanted(row, before, r);
        double got = after->v[r * V_N + row->var];
        /* angles: 359.99999 is 0 */
        double d = fabs(got - want);
        if (row->how == ADD360 || row->how == MINUS180)
            d = MIN(d, 360. - d);
        if (!(d <= row->tol)) {
            TEG_CHECK(FALSE, "[%s] \"%s\" (%s): %s of ray %d is %.7g, expected"
                      " %.7g", g_ds, row->text, via, v_name[row->var], r, got,
                      want);
            return;
        }
    }
}

static gboolean in_list(const char *list, const char *nm)
{
    gchar **v = g_strsplit(list ? list : "", "|", -1);
    gboolean hit = g_strv_contains((const gchar *const *)v, nm);
    g_strfreev(v);
    return hit;
}

/* CfRadial: the values of the rows of a batch, and no other variable touched.
 * `rewritten` is the same file after an edit that changes nothing (the
 * writer itself normalizes a few variables). */
static void check_nc(const Row **set, int nset, const Snap *before,
                     const char *rewritten)
{
    const char *label = set[0]->text;
    int k;
    int a, b;
    GHashTable *names = g_hash_table_new_full(g_str_hash, g_str_equal,
                                              g_free, NULL);
    GHashTableIter it;
    gpointer key;

    g_assert_cmpint(nc_open(rewritten, NC_NOWRITE, &a), ==, NC_NOERR);
    if (nc_open(g_path, NC_NOWRITE, &b) != NC_NOERR) {
        TEG_CHECK(FALSE, "[%s] \"%s\": file unreadable", g_ds, label);
        nc_close(a);
        return;
    }
    teg_nc_collect_vars(a, names);
    g_hash_table_iter_init(&it, names);
    while (g_hash_table_iter_next(&it, &key, NULL)) {
        const char *nm = key;
        size_t na = 0, nb = 0, i;
        double *x, *y;
        for (k = 0; k < nset; k++)
            if (in_list(set[k]->nc, nm) || in_list(set[k]->also, nm)) break;
        if (k < nset) continue;
        x = teg_nc_read(a, nm, &na);
        if (!x) continue;                       /* text */
        y = teg_nc_read(b, nm, &nb);
        if (!y || na != nb) {
            TEG_CHECK(FALSE, "[%s] \"%s\": variable %s went from %zu values"
                      " to %zu", g_ds, label, nm, na, nb);
        } else {
            for (i = 0; i < na; i++)
                if (memcmp(&x[i], &y[i], sizeof(double)) &&
                    !(isnan(x[i]) && isnan(y[i])))
                    break;
            TEG_CHECK(i == na, "[%s] \"%s\": variable %s[%zu] changed from"
                      " %.9g to %.9g", g_ds, label, nm, i, x[i], y[i]);
        }
        g_free(x);
        g_free(y);
    }
    for (k = 0; k < nset; k++) {
        const Row *row = set[k];
        gchar **alt = g_strsplit(row->nc ? row->nc : "", "|", -1);
        size_t n = 0;
        double *y = NULL;
        int i;
        for (i = 0; alt[i] && !y; i++) y = teg_nc_read(b, alt[i], &n);
        TEG_CHECK(y || !row->nc, "[%s] \"%s\": no variable %s", g_ds,
                  row->text, row->nc);
        if (y) {
            /* the first ray is enough: the reader checked them all */
            double want = wanted(row, before, 0) * row->nc_factor;
            TEG_CHECK(fabs(y[0] - want) <= 1.5 * row->tol * row->nc_factor,
                      "[%s] \"%s\": %s in the file is %.9g, expected %.9g",
                      g_ds, row->text, row->nc, y[0], want);
        }
        g_free(y);
        g_strfreev(alt);
    }
    g_hash_table_unref(names);
    nc_close(a);
    nc_close(b);
}

/* What this data set cannot store: a message, and nothing changed. */
static const char *not_storable(const Row *row, const Snap *before)
{
    gboolean dorade = strstr(g_ds, "dorade") != NULL;
    gboolean air = g_str_has_prefix(g_ds, "airborne");

    /* the ship file calls its platform an aircraft, for which Radx writes
     * no other DORADE scan mode than AIR */
    if (row->var == V_SCAN && (air || !strcmp(g_ds, "ship/dorade")))
        return "scan-mode";
    if (row->var == V_IPP2 && dorade) return "ipp2";
    (void)before;
    return NULL;
}

/* A correction of a value the file does not have: refused. */
static gboolean refused(const Row *row, const Snap *before)
{
    return row->how == ADD360 && row->var == V_ROT &&
        before->v[V_ROT] <= -9990.;
}

static void one_batch(int batch, const Snap *before, const Snap *legacy,
                      const char *rewritten)
{
    const Row *set[G_N_ELEMENTS(rows)];
    GString *cmd = g_string_new("");
    gboolean dorade = strstr(g_ds, "dorade") != NULL;
    int nset = 0, mask = 0, nlost = 0, k;
    Snap *after, *l = NULL;
    gchar *m, *label = g_strdup_printf("batch %d", batch);
    guint i;

    for (i = 0; i < G_N_ELEMENTS(rows); i++) {
        if (rows[i].batch != batch || refused(&rows[i], before)) continue;
        g_string_append_printf(cmd, "header-value %s\n", rows[i].text);
        if (not_storable(&rows[i], before)) {
            nlost++;
            continue;
        }
        set[nset++] = &rows[i];
        mask |= 1 << rows[i].var;
    }
    restore_file();
    m = teg_do_it_msgs(0, cmd->str);
    after = snap(0, FALSE);
    if (dorade) l = snap(0, TRUE);
    for (i = 0; i < G_N_ELEMENTS(rows); i++) {
        const char *lost = not_storable(&rows[i], before);
        if (rows[i].batch == batch && lost)
            TEG_CHECK(strstr(m, lost), "[%s] \"%s\" cannot be stored, and the"
                      " message is \"%s\"", g_ds, rows[i].text, m);
    }
    TEG_CHECK(nlost || !*m, "[%s] %s gave the message \"%s\"", g_ds, label, m);
    for (k = 0; k < nset; k++) {
        check_value("reader", set[k], before, after);
        if (l) check_value("legacy reader", set[k], legacy, l);
    }
    same_but(label, before, after, mask);
    if (!dorade) check_nc(set, nset, before, rewritten);
    snap_free(l);
    snap_free(after);
    g_free(m);
    g_free(label);
    g_string_free(cmd, TRUE);
}

/* These must stop the edit, with the reason in gs_complaints, and leave the
 * file alone. */
static void refusals(const Snap *before)
{
    static const char *bad[] = { "bogus is 5.", "angle is 5.",
                                 "cell-spacing is 0.", "scan-mode is 44",
                                 "corr-rot-angle by 5." };
    Snap *b;
    guint i;

    restore_file();
    for (i = 0; i < G_N_ELEMENTS(bad); i++) {
        gchar *cmd;
        if (g_str_has_prefix(bad[i], "corr-rot") &&
            before->v[V_ROT] > -9990.) continue;
        cmd = g_strdup_printf("header-value %s\n", bad[i]);
        teg_do_it(0, cmd);
        TEG_CHECK(return_sed_stuff()->punt &&
                  strstr(gs_complaints->str, "header-value"),
                  "[%s] %s should be refused (punt %d, \"%s\")", g_ds, cmd,
                  return_sed_stuff()->punt, gs_complaints->str);
        g_free(cmd);
    }
    b = snap(0, FALSE);
    same_but("refused edits", before, b, 0);
    snap_free(b);
}

static void combined(const Snap *before)
{
    static const Row az = { "corr-azimuth", V_AZ, ADD360, 5., 1e-4 };
    static const Row r0 = { "range-to-first-cell", V_RANGE0, SET, 500., 1e-2 };
    static const Row gs = { "cell-spacing", V_SPACING, SET, 125., 1e-3 };
    Snap *a, *b;
    int m = 1 << V_AZ | 1 << V_RANGE0 | 1 << V_SPACING;

    /* several at once */
    restore_file();
    teg_do_it(0, "header-value corr-azimuth by 2. degrees\n"
                 "header-value cell-spacing is 125. meters\n"
                 "header-value range-to-first-cell is 500. meters\n"
                 "header-value corr-azimuth by 3. degrees\n");
    a = snap(0, FALSE);
    check_value("combined", &az, before, a);
    check_value("combined", &r0, before, a);
    check_value("combined", &gs, before, a);
    same_but("combined", before, a, m);

    /* later edits neither repeat nor undo them */
    teg_do_it(0, "rewrite\n");
    b = snap(0, FALSE);
    same_but("rewrite after header-value", a, b, 0);
    snap_free(b);
    snap_free(a);

    /* a unique abbreviation */
    restore_file();
    teg_do_it(0, "header-value rot is 77.\n");
    b = snap(0, FALSE);
    if (before->v[V_ROT] > -9990. || b->v[V_ROT] > -9990.) {
        static const Row rot = { "rot", V_ROT, SET, 77., 1e-4 };
        check_value("abbreviation", &rot, before, b);
    }
    same_but("abbreviation", before, b, 1 << V_ROT);
    snap_free(b);
}

/* The text template only takes a number for scan-mode; the handler takes the
 * mode's name as well. */
static void scan_mode_names(void)
{
    struct ui_command c[3];
    char t[3][24] = { "header-value", "scan-mode", "RHI" };
    struct solo_edit_stuff *seds = return_sed_stuff();
    struct dd_general_info *dgi = dd_window_dgi(seds->se_frame);
    int i;

    memset(c, 0, sizeof(c));
    for (i = 0; i < 3; i++) c[i].uc_text = t[i];
    seds->finish_up = seds->punt = NO;
    dgi->new_sweep = YES;
    se_header_value(0, c);
    TEG_CHECK(!seds->punt && dgi->dds->radd->scan_mode == 3,
              "scan-mode RHI: punt %d, mode %d", seds->punt,
              dgi->dds->radd->scan_mode);
    strcpy(t[2], "XYZ");
    se_header_value(0, c);
    TEG_CHECK(seds->punt && dgi->dds->radd->scan_mode == 3,
              "scan-mode XYZ: punt %d, mode %d", seds->punt,
              dgi->dds->radd->scan_mode);
    seds->punt = NO;
    dgi->new_sweep = NO;
}

/* ---- one sweep of a volume ---- */

#define NSWEEPS 14
#define SWEEP    3

static void volume(void)
{
    Snap *before[NSWEEPS], *a;
    TegSweep *v0, *v1;
    gchar *m;
    GString *cmd = g_string_new("");
    guint i;
    int s, mask = 0;
    static const Row vr[] = {
        { "fixed-angle is 12.5", V_FIXED, SET, 12.5, 1e-4 },
        { "nyquist-velocity is 23.45", V_NYQ, SET, 23.45, 1e-4 },
        { "range-to-first-cell is 500.", V_RANGE0, SET, 500., 1e-2 },
        { "corr-azimuth by 5.", V_AZ, ADD360, 5., 1e-4 },
        { "latitude is 12.25", V_LAT, SET, 12.25, 1e-5 },
        { "altitude is 0.5", V_ALT, SET, 0.5, 1e-6 },
    };

    for (s = 0; s < NSWEEPS; s++) before[s] = snap(s, FALSE);
    v0 = teg_read_field(g_tmp, g_file, "VEL", SWEEP);
    g_assert_nonnull(v0);
    for (s = 1; s <= SWEEP; s++)
        g_assert_true(solo_nab_next_file(0, FORWARD, LATEST_VERSION, 1, NO));

    restore_file();
    for (i = 0; i < G_N_ELEMENTS(vr); i++) {
        g_string_append_printf(cmd, "header-value %s\n", vr[i].text);
        mask |= 1 << vr[i].var;
    }
    mask |= 1 << V_AGL;   /* the file has none: the reader shows MSL */
    m = teg_do_it_msgs(0, cmd->str);
    TEG_CHECK(!*m, "volume: message \"%s\"", m);
    g_free(m);
    g_string_free(cmd, TRUE);
    for (s = 0; s < NSWEEPS; s++) {
        gchar *w = g_strdup_printf("sweep %d", s);
        a = snap(s, FALSE);
        for (i = 0; s == SWEEP && i < G_N_ELEMENTS(vr); i++)
            check_value("volume", &vr[i], before[s], a);
        same_but(w, before[s], a, s == SWEEP ? mask : 0);
        snap_free(a);
        g_free(w);
    }

    /* rescale-field on a later sweep: the physical values survive */
    restore_file();
    m = teg_do_it_msgs(0, "rescale-field VEL 20. 100.\n");
    TEG_CHECK(!*m, "volume: rescale-field gave \"%s\"", m);
    g_free(m);
    v1 = teg_read_field(g_tmp, g_file, "VEL", SWEEP);
    {
        long bad = 0, k, tot = (long)v0->nrays * v0->ncells;
        for (k = 0; k < tot; k++)
            if ((v0->v[k] == v0->bad) != (v1->v[k] == v1->bad) ||
                (v0->v[k] != v0->bad && fabsf(v0->v[k] - v1->v[k]) > 0.026f))
                bad++;
        TEG_CHECK(!bad, "volume: %ld of %ld VEL gates wrong after"
                  " rescale-field", bad, tot);
    }
    teg_sweep_free(v0);
    teg_sweep_free(v1);
    for (s = 0; s < NSWEEPS; s++) snap_free(before[s]);
}

/* rescale-field on every ray, in the format's own packing */
static void rescale(void)
{
    TegSweep *a, *b;
    gchar *m;
    long bad = 0, k;

    restore_file();
    a = teg_read_field(g_tmp, g_file, "VEL", 0);
    if (!a) return;
    m = teg_do_it_msgs(0, "rescale-field VEL 20. 100.\n");
    TEG_CHECK(!*m, "[%s] rescale-field gave \"%s\"", g_ds, m);
    b = teg_read_field(g_tmp, g_file, "VEL", 0);
    for (k = 0; k < (long)a->nrays * a->ncells; k++)
        if ((a->v[k] == a->bad) != (b->v[k] == b->bad) ||
            (a->v[k] != a->bad && fabsf(a->v[k] - b->v[k]) > 0.031f))
            bad++;
    TEG_CHECK(!bad, "[%s] %ld VEL gates wrong after rescale-field", g_ds, bad);
    teg_sweep_free(a);
    teg_sweep_free(b);
    g_free(m);
}

static void action(GtkWidget *w, gpointer user_data)
{
    Snap *before, *after, *legacy = NULL;
    gchar *rewritten, *buf = NULL;
    gsize len = 0;
    int b;

    (void)w;
    (void)user_data;
    test_app_runner_pump(20);
    if (!strcmp(g_ds, "volume")) {
        volume();
        return;
    }
    before = snap(0, FALSE);
    if (strstr(g_ds, "dorade")) legacy = snap(0, TRUE);

    /* an edit of the data alone changes no header value */
    rewritten = g_strdup_printf("%s/.rewritten", g_tmp);
    teg_do_it(0, "rewrite\n");
    after = snap(0, FALSE);
    same_but("rewrite", before, after, 0);
    snap_free(after);
    g_assert_true(g_file_get_contents(g_path, &buf, &len, NULL));
    g_assert_true(g_file_set_contents(rewritten, buf, len, NULL));
    g_free(buf);

    for (b = 0; b < 3; b++) one_batch(b, before, legacy, rewritten);
    combined(before);
    if (g_str_has_suffix(g_ds, "/cf1")) refusals(before);
    rescale();
    if (!strcmp(g_ds, "ground/cf1")) scan_mode_names();
    snap_free(before);
    snap_free(legacy);
    g_free(rewritten);
}

static int run_one(const char *ds)
{
    int rc;
    g_ds = ds;
    g_tmp = teg_stage_copy(ds);
    g_file = teg_first_file(g_tmp, NULL);
    g_assert_nonnull(g_file);
    g_path = g_build_filename(g_tmp, g_file, NULL);
    g_assert_true(g_file_get_contents(g_path, &g_bytes, &g_nbytes, NULL));
    teg_enter(g_tmp);
    rc = test_app_runner_run("org.lrose.soloiv.test.cmdsheader", action, NULL);
    teg_enter("/");
    teg_rm_tree(g_tmp);
    return rc ? rc : (teg_failures != 0);
}

#define JOBS 4      /* processes at a time */

int main(int argc, char *argv[])
{
    static const char *sets[] = {
        "ground/cf1", "ground/cf2", "ground/dorade", "airborne/cf1",
        "airborne/cf2", "airborne/dorade", "ship/cf1", "ship/dorade",
        "volume" };
    const char *one = g_getenv("HEADER_VALUE_SET");
    GSubprocessLauncher *l;
    GSubprocess *running[JOBS] = { NULL };
    guint i;
    int failed = 0;

    if (one) {
        g_test_init(&argc, &argv, NULL);
        return run_one(one);
    }
    /* one process per data set */
    l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
    for (i = 0; i < G_N_ELEMENTS(sets) + JOBS; i++) {
        GError *err = NULL;
        GSubprocess **p = &running[i % JOBS];
        if (*p) {
            if (!g_subprocess_wait_check(*p, NULL, &err)) {
                g_printerr("FAILED: data set %s: %s\n", sets[i - JOBS],
                           err->message);
                g_clear_error(&err);
                failed++;
            }
            g_clear_object(p);
        }
        if (i >= G_N_ELEMENTS(sets)) continue;
        g_subprocess_launcher_setenv(l, "HEADER_VALUE_SET", sets[i], TRUE);
        *p = g_subprocess_launcher_spawn(l, &err, argv[0], NULL);
        g_assert_no_error(err);
    }
    g_object_unref(l);
    return failed != 0;
}
