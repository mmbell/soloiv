/* nc_oracle.h
 *
 * Read expected values straight out of a CfRadial file with the netCDF C API,
 * independently of the Radx reader under test.  Works on CfRadial-1 (flat)
 * and CfRadial-2 (grouped) alike: variables are found by name anywhere in
 * the group tree.
 */

#ifndef NC_ORACLE_H
#define NC_ORACLE_H

/* Number of rays (length of the `azimuth` variable). */
int nco_nrays(const char *path);

/* Fetch variable `name` as nrays floats.  A per-ray variable is read as is;
 * a scalar is broadcast to every element.  Returns 0 (out untouched) if the
 * variable is absent or has some other shape. */
int nco_series(const char *path, const char *name, int nrays, float *out);

#endif /* NC_ORACLE_H */
