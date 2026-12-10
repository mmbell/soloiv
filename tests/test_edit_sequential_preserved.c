/* test_edit_sequential_preserved.c
 *
 * Issue #25: a second "OK Do It!" must build on the first, not lose it.
 *
 * Every edit goes EDIT_DO_IT -> se_process_data -> dd_edd -> rio_write_ray /
 * rio_write_sweep_end -> Radx writeToDir. Radx picks a NEW file name for its
 * output (a cfrad2.* CfRadial-2 file for CfRadial-1 input, a "_v-9999" name
 * for DORADE) and leaves the original in place, so two files then carry the
 * same time. The editor and the display pick different ones; a second edit
 * can read the unedited original and the first edit is lost.
 *
 * The desired behaviour: edits overwrite the ORIGINAL file in place, same
 * name, same format.
 *
 * Drives the real GUI path (Editor widget, text typed into the for-each-ray
 * box, "OK Do It!" clicked) twice on a private copy of the ground fixture:
 *   pass 1  despeckle VEL
 *   pass 2  remove-ring in VEL from A to B km.
 * then re-reads the file from disk and requires
 *   (a) every gate pass 1 despeckled is still bad,
 *   (b) the ring is bad,
 *   (c) the directory holds exactly one sweep file, with the original name,
 *   (d) that file is still in the original format.
 *
 * Usage: test_edit_sequential_preserved [cf1|cf2|dorade]   (default cf1)
 * cwd = tests/fixtures; main() stages a private copy and moves into it.
 */

#include "test_edit_gui.h"
#include "test_edit_nc.h"

#define FIELD "VEL"

static char *g_tmpdir;
static char *g_orig;
static TegFormat g_orig_fmt;
static const char *g_fmt = "cf1";

static void sequential_action(GtkWidget *main_window, gpointer user_data)
{
    struct solo_edit_stuff *seds;
    TegSweep *pristine, *after;
    GPtrArray *files;
    gchar *path, *names, *cmd;
    unsigned char *despeckled;
    long ndespeckled = 0, nring_good = 0, lost_a = 0;
    int r, g, run0, a_speckle, ring_g = -1, best = -1, nc, nr;
    float gs;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    pristine = teg_read_field(g_tmpdir, g_orig, FIELD, 0);
    g_assert_nonnull(pristine);
    nr = pristine->nrays;
    nc = pristine->ncells;
    g_assert_cmpint(nc, >, 8);

    /* ---- pass 1: despeckle ---- */
    teg_do_it(0, "despeckle " FIELD "\n");

    /* The gates pass 1 removes: runs of good gates no longer than a_speckle
     * (seds is initialised by now). No boundary => the whole ray. */
    seds = return_sed_stuff();
    a_speckle = seds->a_speckle;
    g_assert_cmpint(a_speckle, >, 0);
    despeckled = g_malloc0((gsize)nr * nc);
    for (r = 0; r < nr; r++) {
        for (g = 0; g < nc; ) {
            if (teg_is_bad(pristine, r, g)) { g++; continue; }
            for (run0 = g; g < nc && !teg_is_bad(pristine, r, g); g++);
            if (g - run0 <= a_speckle) {
                int k;
                for (k = run0; k < g; k++) {
                    despeckled[(gsize)r * nc + k] = 1;
                    ndespeckled++;
                }
            }
        }
    }
    g_message("[sequential:%s] %d rays x %d gates, despeckle(%d) removes %ld gates",
              g_fmt, nr, nc, a_speckle, ndespeckled);
    g_assert_cmpint(ndespeckled, >, 0);   /* fixture must have speckles */

    /* ---- pass 2: ring where data survives despeckle ---- */
    for (g = 0; g + 2 < nc; g++) {
        int good = 0;
        for (r = 0; r < nr; r++)
            if (!teg_is_bad(pristine, r, g + 1) &&
                !despeckled[(gsize)r * nc + g + 1])
                good++;
        if (good > best) { best = good; ring_g = g; }
    }
    g_assert_cmpint(best, >, 0);
    gs = pristine->rng[1] - pristine->rng[0];
    cmd = g_strdup_printf("remove-ring in " FIELD " from %.4f to %.4f km.\n",
                          (pristine->rng[ring_g] - gs / 3.) * .001,
                          (pristine->rng[ring_g + 2] + gs / 3.) * .001);
    g_message("[sequential:%s] second pass: %s(gates %d..%d, %d rays with data)",
              g_fmt, cmd, ring_g, ring_g + 2, best);
    teg_do_it(0, cmd);
    g_free(cmd);

    /* ---- what is on disk now ---- */
    files = teg_list_dir(g_tmpdir);
    names = teg_join_names(files);
    TEG_CHECK(files->len == 1 && g_strcmp0(g_ptr_array_index(files, 0), g_orig) == 0,
              "(c) directory should hold exactly the original sweep file '%s' "
              "but holds %u: [%s]", g_orig, files->len, names);
    g_free(names);
    g_ptr_array_unref(files);

    path = g_build_filename(g_tmpdir, g_orig, NULL);
    TEG_CHECK(teg_file_format(path) == g_orig_fmt,
              "(d) '%s' was %s and is now %s", g_orig,
              teg_format_name(g_orig_fmt), teg_format_name(teg_file_format(path)));
    g_free(path);

    after = teg_read_field(g_tmpdir, g_orig, FIELD, 0);
    TEG_CHECK(after != NULL, "original file '%s' unreadable after the edits", g_orig);
    if (after) {
        TEG_CHECK(after->nrays == nr && after->ncells == nc,
                  "sweep shape changed %dx%d -> %dx%d",
                  nr, nc, after->nrays, after->ncells);
        for (r = 0; r < nr && r < after->nrays; r++) {
            for (g = 0; g < nc && g < after->ncells; g++) {
                if (despeckled[(gsize)r * nc + g] && !teg_is_bad(after, r, g))
                    lost_a++;
                if (g >= ring_g && g <= ring_g + 2 && !teg_is_bad(after, r, g))
                    nring_good++;
            }
        }
        TEG_CHECK(lost_a == 0,
                  "(a) %ld of %ld despeckled gates are good again in '%s' "
                  "(first edit lost)", lost_a, ndespeckled, g_orig);
        TEG_CHECK(nring_good == 0,
                  "(b) %ld ring gates still hold data in '%s' (second edit lost)",
                  nring_good, g_orig);
    }

    teg_sweep_free(after);
    teg_sweep_free(pristine);
    g_free(despeckled);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *rel, *path, *appid;
    int rc;

    g_test_init(&argc, &argv, NULL);
    if (argc > 1) g_fmt = argv[1];

    rel = g_strdup_printf("ground/%s", g_fmt);
    g_tmpdir = teg_stage_copy(rel);
    g_free(rel);
    g_orig = teg_first_file(g_tmpdir, NULL);
    g_assert_nonnull(g_orig);
    path = g_build_filename(g_tmpdir, g_orig, NULL);
    g_orig_fmt = teg_file_format(path);
    g_assert_cmpint(g_orig_fmt, !=, TEG_FMT_UNKNOWN);
    g_free(path);
    teg_enter(g_tmpdir);

    appid = g_strdup_printf("org.lrose.soloiv.test.seqpres.%s", g_fmt);
    rc = test_app_runner_run(appid, sequential_action, NULL);
    g_free(appid);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
