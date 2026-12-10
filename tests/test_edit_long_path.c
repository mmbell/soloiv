/* test_edit_long_path.c
 *
 * A sweep file with a long name in a directory with a long path must load,
 * edit in place and re-read correctly.
 *
 * The dgi kept its directory and file names in 88-byte fields and filled
 * them with unbounded strcpy / slash_path from 128-byte sources, so a
 * realistic long CfRadial name (or a deep directory) overran them into the
 * neighbouring fields. Here the directory path is 115 characters and the
 * file name 110 (both still fit the 128-byte frame/sweep-list fields).
 *
 * Drives the real GUI path ("OK Do It!", despeckle VEL) and checks, with the
 * shim reader (independent of the dgi):
 *   (a) the edit reached the file: despeckled gates are now missing, and no
 *       missing gate came back;
 *   (b) the directory still holds exactly that one file, under its name;
 *   (c) every dgi path field holds its string within its bounds.
 *
 * cwd = tests/fixtures; main() stages the copy and moves into it.
 */

#include <math.h>
#include <sys/stat.h>

#include "test_edit_gui.h"

#define SRC_FILE "cfrad.20140703_215739.317_to_20140703_215757.406_KLTX_SUR.nc"
#define DIR_LEN  115
#define NAME_LEN 110

static char *g_tmproot;     /* g_dir_make_tmp() result */
static char *g_dir;         /* the long directory inside it */
static char *g_name;        /* the long file name */

/* Field `name` of every ray of path, missing gates as NAN (g_free). */
static float *shim_field(const char *path, const char *name,
                         int *nrays, int *ng)
{
    RioVolH vh = rio_vol_open(path);
    float *out = NULL;
    int f, nf, r;
    g_assert_nonnull(vh);
    nf = rio_vol_nfields(vh);
    for (f = 0; f < nf; f++)
        if (!g_strcmp0(rio_vol_field_name(vh, f), name)) break;
    g_assert_cmpint(f, <, nf);
    *nrays = rio_vol_nrays(vh);
    for (r = 0; r < *nrays; r++) {
        const float *d;
        float miss;
        int n, i;
        g_assert_cmpint(rio_vol_ray_field_fl32(vh, r, f, &d, &n, &miss), ==, 0);
        if (!out) {
            *ng = n;
            out = g_new(float, (gsize)*nrays * n);
        }
        g_assert_cmpint(n, ==, *ng);
        for (i = 0; i < n; i++)
            out[(gsize)r * n + i] = d[i] == miss ? NAN : d[i];
    }
    rio_vol_close(vh);
    return out;
}

static void check_dgi_fields(int win)
{
    struct dd_general_info *dgi = dd_window_dgi(win);
    if (!dgi) return;
#define FITS(f) TEG_CHECK(strnlen(dgi->f, sizeof(dgi->f)) < sizeof(dgi->f), \
                          "(c) window %d: dgi->" #f " overruns its %zu bytes", \
                          win, sizeof(dgi->f))
    FITS(directory_name);
    FITS(sweep_file_name);
    FITS(orig_sweep_file_name);
    FITS(volume_file_name);
#undef FITS
}

static void long_path_action(GtkWidget *main_window, gpointer user_data)
{
    gchar *path, *msgs;
    GPtrArray *files;
    float *before, *after;
    int nr, ng, nr2, ng2, i, removed = 0, revived = 0;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    path = g_build_filename(g_dir, g_name, NULL);
    before = shim_field(path, "VEL", &nr, &ng);

    msgs = teg_do_it_msgs(0, "despeckle VEL\n");
    if (*msgs)
        g_message("[long_path] messages: %s", msgs);

    files = teg_list_dir(g_dir);
    TEG_CHECK(files->len == 1 &&
              !g_strcmp0(g_ptr_array_index(files, 0), g_name),
              "(b) the directory holds %u files, not just '%s'",
              files->len, g_name);
    g_ptr_array_unref(files);

    after = shim_field(path, "VEL", &nr2, &ng2);
    TEG_CHECK(nr2 == nr && ng2 == ng, "sweep shape changed");
    if (nr2 == nr && ng2 == ng) {
        for (i = 0; i < nr * ng; i++) {
            if (!isnan(before[i]) && isnan(after[i])) removed++;
            if (isnan(before[i]) && !isnan(after[i])) revived++;
        }
    }
    g_message("[long_path] despeckle removed %d gates, revived %d",
              removed, revived);
    TEG_CHECK(removed > 0, "(a) the edit did not reach '%s'", path);
    TEG_CHECK(revived == 0, "(a) %d missing gates came back", revived);

    check_dgi_fields(0);                        /* the frame */
    check_dgi_fields(return_sed_stuff()->se_frame);   /* the editor */

    g_free(before);
    g_free(after);
    g_free(msgs);
    g_free(path);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    const char *fx = g_getenv("SOLOIV_FIXTURE_DIR");
    gchar *src, *dst, *buf = NULL, *pad;
    gsize len = 0;
    size_t n;
    int rc;

    g_test_init(&argc, &argv, NULL);

    /* a DIR_LEN-character directory path */
    g_tmproot = g_dir_make_tmp("soloiv_lp_XXXXXX", NULL);
    g_assert_nonnull(g_tmproot);
    n = strlen(g_tmproot) + 1;
    g_assert_cmpint(n, <, DIR_LEN - 8);
    pad = g_strnfill(DIR_LEN - n, 'd');
    g_dir = g_build_filename(g_tmproot, pad, NULL);
    g_free(pad);
    g_assert_cmpint(strlen(g_dir), ==, DIR_LEN);
    g_assert_cmpint(g_mkdir(g_dir, 0755), ==, 0);

    /* a NAME_LEN-character CfRadial name: a long scan name */
    pad = g_strnfill(NAME_LEN - strlen(SRC_FILE) - 1, 'L');
    g_name = g_strdup_printf("%.*s_%s_SUR.nc",
                             (int)(strlen(SRC_FILE) - strlen("_SUR.nc")),
                             SRC_FILE, pad);
    g_free(pad);
    g_assert_cmpint(strlen(g_name), ==, NAME_LEN);

    src = g_build_filename(fx && *fx ? fx : SOLOIV_FIXTURE_DIR,
                           "ground", "cf1", SRC_FILE, NULL);
    dst = g_build_filename(g_dir, g_name, NULL);
    g_assert_true(g_file_get_contents(src, &buf, &len, NULL));
    g_assert_true(g_file_set_contents(dst, buf, len, NULL));
    g_free(buf);
    g_free(src);
    g_free(dst);

    teg_enter(g_dir);
    rc = test_app_runner_run("org.lrose.soloiv.test.longpath",
                             long_path_action, NULL);
    teg_enter("/");
    teg_rm_tree(g_dir);
    g_rmdir(g_tmproot);
    return rc ? rc : (teg_failures != 0);
}
