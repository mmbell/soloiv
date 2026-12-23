/* test_edit_metadata_preserved.c
 *
 * Issue #25: an edit must not lose file metadata.
 *
 * After an "OK Do It!" the written sweep must carry everything the input
 * did, not just the gate data. The editor rebuilds the output volume from
 * its own dgi (rio_write_ray / rio_write_sweep_end), so anything the dgi does
 * not model -- per-ray nyquist velocity, wind and altitude-AGL georeference
 * columns, beam widths, correction factors, field names longer than the
 * 8-character DORADE name -- is at risk.
 *
 * Drives the real Editor on a private copy of a fixture, then compares the
 * edited file with the pristine copy through the netCDF C API (CfRadial-1
 * and CfRadial-2 alike; variables are looked up recursively through the
 * sweep groups):
 *   - the edit is in the file that carries the original name (a
 *     precondition for the comparison to mean anything),
 *   - per-ray: nyquist_velocity, altitude_agl, eastward/northward/vertical
 *     wind, heading/pitch change rate, azimuth, elevation, time, ...
 *   - scalars: radar_beam_width_h/_v, antenna gains, *_correction, ...
 *   - the set of 2-D field variables (including names > 8 characters),
 *   - bit-exact raw data of every NOT edited short field,
 *   - a few global attributes (Conventions, instrument/site names, ...).
 *
 * The comparison runs against whichever file holds the edit, so with the
 * current write path (edit lands in a new cfrad2.* file) it reports exactly
 * what that file lost, in addition to the file-name failure.
 *
 * Usage: test_edit_metadata_preserved <set>/<fmt>
 *        e.g. airborne/cf1  airborne/cf2  ship/cf1   (default airborne/cf1)
 * cwd = tests/fixtures; main() stages a private copy and chdirs into it.
 */

#include <math.h>
#include "test_edit_gui.h"
#include "test_edit_nc.h"

#define EDITED   "VEL"
#define ASSIGNED 63.0f

static char *g_tmpdir;
static char *g_orig;
static const char *g_set = "airborne/cf1";

static const char *PER_RAY[] = {
    "time", "azimuth", "elevation", "nyquist_velocity", "unambiguous_range",
    "pulse_width", "prt", "prt_ratio", "n_samples", "scan_rate",
    "measured_transmit_power_h", "measured_transmit_power_v",
    "latitude", "longitude", "altitude", "altitude_agl",
    "heading", "roll", "pitch", "drift", "rotation", "tilt",
    "eastward_velocity", "northward_velocity", "vertical_velocity",
    "eastward_wind", "northward_wind", "vertical_wind",
    "heading_change_rate", "pitch_change_rate", "georef_time", NULL
};

static const char *SCALARS[] = {
    "radar_beam_width_h", "radar_beam_width_v",
    "radar_antenna_gain_h", "radar_antenna_gain_v", "radar_rx_bandwidth",
    "frequency", "range", "ray_gate_spacing",
    "azimuth_correction", "elevation_correction", "range_correction",
    "longitude_correction", "latitude_correction",
    "pressure_altitude_correction", "altitude_correction",
    "eastward_velocity_correction", "northward_velocity_correction",
    "vertical_velocity_correction", "heading_correction", "roll_correction",
    "pitch_correction", "drift_correction", "rotation_correction",
    "tilt_correction", NULL
};

static const char *GLOBAL_ATTRS[] = {
    "Conventions", "title", "institution", "source", "references",
    "instrument_name", "scan_name", NULL
};

static gboolean same_double(double a, double b, double tol)
{
    if (isnan(a) || isnan(b))
        return isnan(a) && isnan(b);
    /* relative: some values are tiny (a CfRadial-2 receiver bandwidth) */
    return fabs(a - b) <= tol * fabs(b);
}

/* Raw-exact (tol 0) or toleranced comparison. A one-element array equal to
 * every element of the other is accepted either way round: CfRadial-1 and
 * CfRadial-2 differ in whether a constant is stored per ray or once. */
static gboolean same_arrays(const double *a, size_t na, const double *b,
                            size_t nb, double tol)
{
    size_t i;
    if (na == nb) {
        for (i = 0; i < na; i++)
            if (!same_double(a[i], b[i], tol))
                return FALSE;
        return TRUE;
    }
    if (na == 1) {
        for (i = 0; i < nb; i++)
            if (!same_double(a[0], b[i], tol))
                return FALSE;
        return TRUE;
    }
    if (nb == 1) {
        for (i = 0; i < na; i++)
            if (!same_double(a[i], b[0], tol))
                return FALSE;
        return TRUE;
    }
    return FALSE;
}

/* Collect the names of 2-D short/float/double variables whose second
 * dimension is "range": the field variables. */
static void collect_fields(int gid, GHashTable *set, GHashTable *shorts)
{
    int nvars = 0, ngrps = 0, i, *gids;

    nc_inq_nvars(gid, &nvars);
    for (i = 0; i < nvars; i++) {
        int ndims, dims[NC_MAX_VAR_DIMS];
        char nm[NC_MAX_NAME + 1], dn[NC_MAX_NAME + 1];
        nc_type type;

        nc_inq_var(gid, i, nm, &type, &ndims, dims, NULL);
        if (ndims != 2) continue;
        nc_inq_dimname(gid, dims[1], dn);
        if (strcmp(dn, "range")) continue;
        g_hash_table_add(set, g_strdup(nm));
        if (type == NC_SHORT)
            g_hash_table_add(shorts, g_strdup(nm));
    }
    if (nc_inq_grps(gid, &ngrps, NULL) != NC_NOERR || ngrps < 1)
        return;
    gids = g_new(int, ngrps);
    nc_inq_grps(gid, &ngrps, gids);
    for (i = 0; i < ngrps; i++)
        collect_fields(gids[i], set, shorts);
    g_free(gids);
}

static gchar *join_set(GHashTable *set)
{
    GList *keys = g_hash_table_get_keys(set), *l;
    GString *s = g_string_new("");
    keys = g_list_sort(keys, (GCompareFunc)g_strcmp0);
    for (l = keys; l; l = l->next)
        g_string_append_printf(s, "%s%s", s->len ? " " : "", (char *)l->data);
    g_list_free(keys);
    return g_string_free(s, FALSE);
}

static gboolean get_text_attr(int ncid, const char *name, gchar **out)
{
    size_t len;
    nc_type type;

    if (nc_inq_att(ncid, NC_GLOBAL, name, &type, &len) != NC_NOERR)
        return FALSE;
    if (type == NC_CHAR) {
        char *buf = g_malloc0(len + 1);
        nc_get_att_text(ncid, NC_GLOBAL, name, buf);
        *out = buf;
    } else {
        double d = 0;
        nc_get_att_double(ncid, NC_GLOBAL, name, &d);
        *out = g_strdup_printf("%.17g", d);
    }
    return TRUE;
}

static void compare_vars(int before, int after, const char **names,
                         const char *kind, const char *file)
{
    int i;
    for (i = 0; names[i]; i++) {
        size_t nb = 0, na = 0;
        double *b = teg_nc_read(before, names[i], &nb);
        double *a;

        if (!b) continue;               /* the input never had it */
        a = teg_nc_read(after, names[i], &na);
        TEG_CHECK(a != NULL, "%s '%s' is missing from '%s'", kind, names[i], file);
        if (a) {
            /* times are re-encoded to the millisecond; the rest must match */
            double tol = strstr(names[i], "time") ? 2e-3 : 1e-6;
            TEG_CHECK(same_arrays(a, na, b, nb, tol),
                      "%s '%s' differs from the input in '%s' (%zu vs %zu values)",
                      kind, names[i], file, na, nb);
            g_free(a);
        }
        g_free(b);
    }
}

/* name of the file in the temp dir that carries the edit (VEL assigned),
 * or NULL */
static char *find_edited_file(void)
{
    GPtrArray *files = teg_list_dir(g_tmpdir);
    char *hit = NULL;
    guint i;

    for (i = 0; i < files->len && !hit; i++) {
        const char *nm = g_ptr_array_index(files, i);
        TegSweep *t = teg_read_field(g_tmpdir, nm, EDITED, 0);
        if (t) {
            long k, tot = (long)t->nrays * t->ncells, n = 0;
            for (k = 0; k < tot; k++)
                if (t->v[k] != t->bad && fabsf(t->v[k] - ASSIGNED) < 0.5f) n++;
            if (n == tot) hit = g_strdup(nm);
            teg_sweep_free(t);
        }
    }
    g_ptr_array_unref(files);
    return hit;
}

static void metadata_action(GtkWidget *main_window, gpointer user_data)
{
    int nc_before = 0, nc_after = 0, i;
    gchar *opath, *epath, *edited, *tmpcopy, *snapdir;
    GHashTable *fb, *fa, *sb, *sa;
    GHashTableIter it;
    gpointer key;
    gchar *jb, *ja;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    /* snapshot the input: keep a second copy to compare against */
    opath = g_build_filename(g_tmpdir, g_orig, NULL);
    snapdir = g_dir_make_tmp("soloiv_i25snap_XXXXXX", NULL);
    g_assert_nonnull(snapdir);
    tmpcopy = g_build_filename(snapdir, "input.nc", NULL);
    {
        gchar *buf = NULL;
        gsize len = 0;
        g_assert_true(g_file_get_contents(opath, &buf, &len, NULL));
        g_assert_true(g_file_set_contents(tmpcopy, buf, len, NULL));
        g_free(buf);
    }
    g_assert_cmpint(nc_open(tmpcopy, NC_NOWRITE, &nc_before), ==, NC_NOERR);

    teg_do_it(0, "assign-value of 63.0 in " EDITED "\n");

    edited = find_edited_file();
    TEG_CHECK(edited != NULL, "the edit is not in any file of the directory");
    TEG_CHECK(edited && !strcmp(edited, g_orig),
              "the edit is in '%s', not in the original '%s'",
              edited ? edited : "(none)", g_orig);
    if (!edited)
        edited = g_strdup(g_orig);

    epath = g_build_filename(g_tmpdir, edited, NULL);
    g_assert_cmpint(nc_open(epath, NC_NOWRITE, &nc_after), ==, NC_NOERR);

    compare_vars(nc_before, nc_after, PER_RAY, "per-ray variable", edited);
    compare_vars(nc_before, nc_after, SCALARS, "scalar variable", edited);

    /* global attributes */
    for (i = 0; GLOBAL_ATTRS[i]; i++) {
        gchar *b = NULL, *a = NULL;
        if (!get_text_attr(nc_before, GLOBAL_ATTRS[i], &b)) continue;
        TEG_CHECK(get_text_attr(nc_after, GLOBAL_ATTRS[i], &a),
                  "global attribute '%s' is missing from '%s'", GLOBAL_ATTRS[i], edited);
        TEG_CHECK(!a || !strcmp(a, b),
                  "global attribute '%s' changed: '%s' -> '%s'",
                  GLOBAL_ATTRS[i], b, a);
        g_free(a);
        g_free(b);
    }

    /* the field-variable list, long names included */
    fb = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    fa = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    sb = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    sa = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    collect_fields(nc_before, fb, sb);
    collect_fields(nc_after, fa, sa);
    jb = join_set(fb);
    ja = join_set(fa);
    TEG_CHECK(!strcmp(jb, ja), "field variables changed.\n  input:  %s\n  edited: %s",
              jb, ja);
    g_free(jb);
    g_free(ja);

    /* bit-exact raw data of every short field that was not edited */
    g_hash_table_iter_init(&it, sb);
    while (g_hash_table_iter_next(&it, &key, NULL)) {
        const char *nm = key;
        size_t nb = 0, na = 0;
        double *b, *a;
        if (!strcmp(nm, EDITED)) continue;
        b = teg_nc_read(nc_before, nm, &nb);
        a = teg_nc_read(nc_after, nm, &na);
        TEG_CHECK(a != NULL && na == nb && same_arrays(a, na, b, nb, 0.0),
                  "unedited field '%s' is not bit-identical in '%s'", nm, edited);
        g_free(a);
        g_free(b);
    }

    nc_close(nc_before);
    nc_close(nc_after);
    g_hash_table_destroy(fb);
    g_hash_table_destroy(fa);
    g_hash_table_destroy(sb);
    g_hash_table_destroy(sa);
    g_free(opath);
    g_free(epath);
    g_free(edited);
    g_remove(tmpcopy);
    g_rmdir(snapdir);
    g_free(snapdir);
    g_free(tmpcopy);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *appid, *p;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_set = argv[1];

    g_tmpdir = teg_stage_copy(g_set);
    g_orig = teg_first_file(g_tmpdir, NULL);
    g_assert_nonnull(g_orig);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.metapres.%s", g_set);
    for (p = appid; *p; p++)
        if (*p == '/') *p = '_';
    rc = test_app_runner_run(appid, metadata_action, NULL);
    g_free(appid);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
