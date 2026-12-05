/* nc_oracle.c -- see nc_oracle.h */

#include <glib.h>
#include <netcdf.h>

#include "nc_oracle.h"

/* Depth-first search of the group tree for variable `name`. */
static int find_var(int ncid, const char *name, int *gid, int *vid)
{
    int ngrps = 0, i, *gids;
    if (nc_inq_varid(ncid, name, vid) == NC_NOERR) { *gid = ncid; return 1; }
    nc_inq_grps(ncid, &ngrps, NULL);
    if (!ngrps) return 0;
    gids = g_new(int, ngrps);
    nc_inq_grps(ncid, &ngrps, gids);
    for (i = 0; i < ngrps; i++)
        if (find_var(gids[i], name, gid, vid)) { g_free(gids); return 1; }
    g_free(gids);
    return 0;
}

int nco_nrays(const char *path)
{
    int ncid, vid, gid, dimids[NC_MAX_VAR_DIMS];
    size_t len = 0;

    if (nc_open(path, NC_NOWRITE, &ncid) != NC_NOERR) return -1;
    if (find_var(ncid, "azimuth", &gid, &vid)) {
        nc_inq_vardimid(gid, vid, dimids);
        nc_inq_dimlen(gid, dimids[0], &len);
    }
    nc_close(ncid);
    return (int)len;
}

int nco_series(const char *path, const char *name, int nrays, float *out)
{
    int ncid, gid, vid, ndims, i, ok = 0;
    int dimids[NC_MAX_VAR_DIMS];
    size_t len = 1, start[1] = {0}, count[1];

    if (nc_open(path, NC_NOWRITE, &ncid) != NC_NOERR) return 0;
    if (find_var(ncid, name, &gid, &vid)) {
        nc_inq_varndims(gid, vid, &ndims);
        if (ndims == 0) {
            float v;
            nc_get_var_float(gid, vid, &v);
            for (i = 0; i < nrays; i++) out[i] = v;
            ok = 1;
        } else if (ndims == 1) {
            nc_inq_vardimid(gid, vid, dimids);
            nc_inq_dimlen(gid, dimids[0], &len);
            if ((int)len == nrays) {
                count[0] = len;
                nc_get_vara_float(gid, vid, start, count, out);
                ok = 1;
            }
        }
    }
    nc_close(ncid);
    return ok;
}
