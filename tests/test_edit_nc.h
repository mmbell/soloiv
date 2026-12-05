/* test_edit_nc.h
 *
 * netCDF-C helpers for the issue #25 tests: classify a sweep file's format
 * and read variables by name from a CfRadial-1 (flat) or CfRadial-2
 * (grouped) file. Header-only; needs the netCDF include path (s2 exports
 * it publicly).
 */

#ifndef TEST_EDIT_NC_H
#define TEST_EDIT_NC_H

#include <netcdf.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    TEG_FMT_UNKNOWN = 0,
    TEG_FMT_DORADE,
    TEG_FMT_CF1,        /* CfRadial-1: flat, "time" dimension at the root */
    TEG_FMT_CF2         /* CfRadial-2: sweep_NNNN groups */
} TegFormat;

static const char *teg_format_name(TegFormat f)
{
    switch (f) {
    case TEG_FMT_DORADE: return "DORADE";
    case TEG_FMT_CF1:    return "CfRadial-1";
    case TEG_FMT_CF2:    return "CfRadial-2";
    default:             return "unknown";
    }
}

static TegFormat teg_file_format(const char *path)
{
    int ncid, gid, dimid;
    TegFormat f = TEG_FMT_UNKNOWN;

    if (nc_open(path, NC_NOWRITE, &ncid) != NC_NOERR) {
        /* not netCDF: DORADE sweepfiles start with a 4-char block id */
        gchar *buf = NULL;
        gsize len = 0;
        if (g_file_get_contents(path, &buf, &len, NULL)) {
            if (len >= 4 && (!memcmp(buf, "COMM", 4) ||
                             !memcmp(buf, "SSWB", 4) ||
                             !memcmp(buf, "VOLD", 4)))
                f = TEG_FMT_DORADE;
            g_free(buf);
        }
        return f;
    }
    if (nc_inq_dimid(ncid, "time", &dimid) == NC_NOERR)
        f = TEG_FMT_CF1;
    else if (nc_inq_ncid(ncid, "sweep_0001", &gid) == NC_NOERR)
        f = TEG_FMT_CF2;
    nc_close(ncid);
    return f;
}

/* Find variable `name` in group `gid` or, recursively, in any subgroup.
 * On success returns TRUE and sets *out_gid / *out_varid. */
static gboolean teg_nc_find_var(int gid, const char *name,
                                int *out_gid, int *out_varid)
{
    int varid, ngrps = 0, i;
    int *gids;

    if (nc_inq_varid(gid, name, &varid) == NC_NOERR) {
        *out_gid = gid;
        *out_varid = varid;
        return TRUE;
    }
    if (nc_inq_grps(gid, &ngrps, NULL) != NC_NOERR || ngrps < 1)
        return FALSE;
    gids = g_new(int, ngrps);
    nc_inq_grps(gid, &ngrps, gids);
    for (i = 0; i < ngrps; i++) {
        if (teg_nc_find_var(gids[i], name, out_gid, out_varid)) {
            g_free(gids);
            return TRUE;
        }
    }
    g_free(gids);
    return FALSE;
}

/* Read variable `name` (any numeric type) as doubles with scale/offset
 * unapplied (raw values, so a bit-exact comparison is a raw comparison).
 * Returns a g_malloc'd array and the element count, or NULL if absent. */
static double *teg_nc_read(int ncid, const char *name, size_t *count)
{
    int gid, varid, ndims, dims[NC_MAX_VAR_DIMS], i;
    size_t n = 1, len;
    double *buf;

    if (!teg_nc_find_var(ncid, name, &gid, &varid))
        return NULL;
    nc_inq_varndims(gid, varid, &ndims);
    nc_inq_vardimid(gid, varid, dims);
    for (i = 0; i < ndims; i++) {
        nc_inq_dimlen(gid, dims[i], &len);
        n *= len;
    }
    buf = g_new(double, n ? n : 1);
    if (nc_get_var_double(gid, varid, buf) != NC_NOERR) {
        g_free(buf);
        return NULL;
    }
    *count = n;
    return buf;
}

/* Recursively collect the names of every variable in the file into set
 * (a GHashTable of g_strdup'd names -> NULL). */
static void teg_nc_collect_vars(int gid, GHashTable *set)
{
    int nvars = 0, ngrps = 0, i;
    int *gids;
    char nm[NC_MAX_NAME + 1];

    nc_inq_nvars(gid, &nvars);
    for (i = 0; i < nvars; i++) {
        if (nc_inq_varname(gid, i, nm) == NC_NOERR)
            g_hash_table_add(set, g_strdup(nm));
    }
    if (nc_inq_grps(gid, &ngrps, NULL) != NC_NOERR || ngrps < 1)
        return;
    gids = g_new(int, ngrps);
    nc_inq_grps(gid, &ngrps, gids);
    for (i = 0; i < ngrps; i++)
        teg_nc_collect_vars(gids[i], set);
    g_free(gids);
}

#endif /* TEST_EDIT_NC_H */
