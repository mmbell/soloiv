/* test_edit_volume_inplace.c
 *
 * Issue #25: editing one sweep of a multi-sweep CfRadial volume must rewrite
 * the volume in place.
 *
 * Today the Radx writer names its output from the written sweep's own
 * start/end times, so an edit of sweep N produces a NEW single-sweep file
 * next to the volume. The edit is then invisible to anything that still
 * reads the volume, and the volume and the new file compete for the same
 * time slot.
 *
 * Desired behaviour pinned here (REPLACES test_multisweep_edit_safe and
 * test_edit_refresh_multisweep, which assert the old per-sweep-file
 * behaviour and must be deleted when the fix lands): the volume is rewritten
 * whole, in place:
 *   - the directory still holds ONE file, with the original name,
 *   - it still has all 14 sweeps,
 *   - the edited sweep (3) is edited,
 *   - every other sweep is unchanged from the pristine fixture,
 *   - after the replot frame 0 still shows sweep 3 of that file.
 *
 * The edit assigns a constant to every gate of the field (the fixture is
 * range-clipped and sweep 3 has no data, so a delete would change nothing).
 * Drives the real Editor ("OK Do It!") after stepping frame 0 to sweep 3 with
 * the same navigation call the sweep arrows use.
 *
 * cwd = tests/fixtures; main() stages a private copy of volume/ and chdirs.
 */

#include <math.h>
#include "dd_files.h"          /* LATEST_VERSION */
#include "test_edit_gui.h"
#include "test_edit_nc.h"

#define EDIT_SWEEP 3
#define NSWEEPS    14
#define FIELD      "DBZ"
#define ASSIGNED   7.0f   /* the fixture's sweep 3 holds no DBZ data at all */

static char *g_tmpdir;
static char *g_pristine;   /* second, never-edited copy (short path: dgi
                            * directory_name is a small fixed buffer) */
static char *g_orig;

/* gates holding the assigned value (7.0) */
static long count_assigned(const TegSweep *s)
{
    long n = 0, i, tot = (long)s->nrays * s->ncells;
    for (i = 0; i < tot; i++)
        if (s->v[i] != s->bad && fabsf(s->v[i] - ASSIGNED) < 0.5f) n++;
    return n;
}

static void volume_action(GtkWidget *main_window, gpointer user_data)
{
    struct dd_general_info *dgi;
    WW_PTR wwptr;
    TegSweep *pristine[NSWEEPS] = { NULL }, *t;
    GPtrArray *files;
    gchar *names, *path;
    float want_angle;
    int s, nc_sweeps = -1, ncid = 0, dimid;
    size_t len;
    
    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    /* pristine copies of every sweep, read straight from the fixture dir */
    for (s = 0; s < NSWEEPS; s++) {
        pristine[s] = teg_read_field(g_pristine, g_orig, FIELD, s);
        g_assert_nonnull(pristine[s]);
    }
    g_assert_cmpint(count_assigned(pristine[EDIT_SWEEP]), ==, 0);

    /* step frame 0 to sweep 3 the way the sweep-forward arrow does */
    dgi = dd_window_dgi(0);
    g_assert_cmpint(rio_volume_nsweeps(dgi), ==, NSWEEPS);
    for (s = 1; s <= EDIT_SWEEP; s++)
        g_assert_true(solo_nab_next_file(0, FORWARD, LATEST_VERSION, 1, NO));
    g_assert_cmpint(rio_current_sweep(dgi), ==, EDIT_SWEEP);
    want_angle = dgi->dds->swib->fixed_angle;

    /* ---- the edit: give every gate of the displayed sweep a value ---- */
    teg_do_it(0, "assign-value of 7.0 in " FIELD "\n");

    /* ---- one file, original name ---- */
    files = teg_list_dir(g_tmpdir);
    names = teg_join_names(files);
    TEG_CHECK(files->len == 1 && !g_strcmp0(g_ptr_array_index(files, 0), g_orig),
              "directory should hold only the original volume '%s' but holds %u: [%s]",
              g_orig, files->len, names);
    g_free(names);
    g_ptr_array_unref(files);

    /* ---- still a 14-sweep volume ---- */
    path = g_build_filename(g_tmpdir, g_orig, NULL);
    if (nc_open(path, NC_NOWRITE, &ncid) == NC_NOERR) {
        if (nc_inq_dimid(ncid, "sweep", &dimid) == NC_NOERR &&
            nc_inq_dimlen(ncid, dimid, &len) == NC_NOERR)
            nc_sweeps = (int)len;
        nc_close(ncid);
    }
    g_free(path);
    TEG_CHECK(nc_sweeps == NSWEEPS,
              "'%s' should still have %d sweeps, has %d", g_orig, NSWEEPS, nc_sweeps);

    /* ---- sweep 3 edited, the rest untouched ---- */
    for (s = 0; s < NSWEEPS; s++) {
        t = teg_read_field(g_tmpdir, g_orig, FIELD, s);
        if (!t) {
            TEG_CHECK(FALSE, "sweep %d of '%s' unreadable after the edit", s, g_orig);
            continue;
        }
        if (s == EDIT_SWEEP) {
            long tot = (long)t->nrays * t->ncells;
            TEG_CHECK(count_assigned(t) == tot,
                      "sweep %d: only %ld of %ld " FIELD " gates hold the assigned "
                      "value in '%s' (edit not in the volume)",
                      s, count_assigned(t), tot, g_orig);
        } else {
            TEG_CHECK(t->nrays == pristine[s]->nrays &&
                      t->ncells == pristine[s]->ncells &&
                      !memcmp(t->v, pristine[s]->v,
                              sizeof(float) * (gsize)t->nrays * t->ncells),
                      "sweep %d (not edited) changed", s);
        }
        teg_sweep_free(t);
    }

    /* ---- after the replot the frame is still on sweep 3 of that file ---- */
    test_app_runner_pump(30);
    wwptr = solo_return_wwptr(0);
    dgi = dd_window_dgi(0);
    TEG_CHECK(rio_current_sweep(dgi) == EDIT_SWEEP,
              "frame 0 shows sweep %d after the edit, expected %d",
              rio_current_sweep(dgi), EDIT_SWEEP);
    TEG_CHECK(dgi->dds->swib->fixed_angle == want_angle,
              "frame 0 fixed angle %.3f after the edit, expected %.3f",
              dgi->dds->swib->fixed_angle, want_angle);
    TEG_CHECK(!strcmp(wwptr->sweep->file_name, g_orig),
              "frame 0 points at '%s', expected '%s'",
              wwptr->sweep->file_name, g_orig);

    for (s = 0; s < NSWEEPS; s++)
        teg_sweep_free(pristine[s]);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    int rc;

    g_test_init(&argc, &argv, NULL);

    g_pristine = teg_stage_copy("volume");
    g_tmpdir = teg_stage_copy("volume");
    g_orig = teg_first_file(g_tmpdir, NULL);
    g_assert_nonnull(g_orig);
    teg_enter(g_tmpdir);

    rc = test_app_runner_run("org.lrose.soloiv.test.volinplace",
                             volume_action, NULL);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    teg_rm_tree(g_pristine);
    return rc ? rc : (teg_failures != 0);
}
