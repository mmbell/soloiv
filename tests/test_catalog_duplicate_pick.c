/* test_catalog_duplicate_pick.c
 *
 * Issue #25: when two sweep files in a directory carry the same time (the
 * original and the file the Radx writer produced next to it), the editor and
 * the display must agree on which one is "the latest".
 *
 * Editor: se_gen_sweep_list -> dd_sweepfile_list_v3 (translate/swp_file_acc.c)
 *         picks the entry out of the per-time version tree for the version
 *         the sweep-file-input control holds (the frame's version_num,
 *         LATEST_VERSION = -1, copied by se_set_sfic_from_frame).
 * Display: d_mddir_file_info_v3 (translate/dd_files.c) maps LATEST_VERSION
 *         to 99999 and goes through ddfn_search.
 *
 * Both walk the same catalog but pick differently, so a second edit can read
 * the unedited original while the display shows the first edit. Even after
 * the write path is fixed to overwrite in place, a directory can hold such a
 * pair (an old Radx-written file next to its original), so the choice must
 * be one and the same.
 *
 * Builds two private directories holding the ground CfRadial-1 file and the
 * CfRadial-2 file (same time), created in opposite orders, and requires the
 * editor's choice to equal the display's choice in both.
 *
 * cwd = tests/fixtures.
 */

#include "test_edit_gui.h"
#include "dd_files.h"
#include "input_sweepfiles.h"

#define DISPLAY_DIR 5

static void copy_file(const char *srcdir, const char *name, const char *dstdir)
{
    gchar *from = g_build_filename(srcdir, name, NULL);
    gchar *to = g_build_filename(dstdir, name, NULL);
    gchar *buf = NULL;
    gsize len = 0;
    g_assert_true(g_file_get_contents(from, &buf, &len, NULL));
    g_assert_true(g_file_set_contents(to, buf, len, NULL));
    g_free(buf);
    g_free(from);
    g_free(to);
}

/* editor's choice: the file dd_sweepfile_list_v3 puts first at version 99999 */
static gboolean editor_pick(const char *dir, char *name, size_t cap)
{
    struct dd_input_sweepfiles_v3 *dis;
    struct unique_sweepfile_info_v3 *usi;
    gchar *dslash = g_strdup_printf("%s/", dir);
    int rn, nn;
    char *radar;

    ddir_rescan_urgent(SE_FRAME);
    g_assert_cmpint(ddir_files_v3(SE_FRAME, dslash), >, 0);
    g_assert_cmpint(mddir_num_radars_v3(SE_FRAME), >, 0);
    radar = mddir_radar_name_v3(SE_FRAME, 0);
    rn = mddir_radar_num_v3(SE_FRAME, radar);
    g_assert_cmpint(rn, >=, 0);

    dis = dd_return_sweepfile_structs_v3();
    usi = dis->usi_top;
    usi->dir_num = usi->radar_num = SE_FRAME;
    usi->ddir_radar_num = rn;
    /* what the editor really requests: se_set_sfic_from_frame copies the
     * frame's version_num into sfic->version, and se_gen_sweep_list hands
     * that to dd_sweepfile_list_v3. A frame following the latest file holds
     * LATEST_VERSION (-1), which is not the 99999 the display resolves it to. */
    usi->version = (int)solo_return_wwptr(0)->sweep->version_num;
    usi->new_version_flag = NO;
    g_strlcpy(usi->directory, dslash, sizeof(usi->directory));
    g_free(dslash);

    nn = dd_sweepfile_list_v3(usi, 0.0, 1.0e12);
    if (nn < 1)
        return FALSE;
    ddfn_file_name(usi->final_swp_list[0], name);
    (void)cap;
    return TRUE;
}

/* the display's choice: what the frame resolves for the latest version */
static gboolean display_pick(const char *dir, char *name, size_t cap)
{
    gchar *dslash = g_strdup_printf("%s/", dir);
    char info[256], fname[256] = "";
    int rn, ver = 0;
    double t;
    char *radar;

    ddir_rescan_urgent(DISPLAY_DIR);
    g_assert_cmpint(mddir_file_list_v3(DISPLAY_DIR, dslash), >, 0);
    g_free(dslash);
    radar = mddir_radar_name_v3(DISPLAY_DIR, 0);
    rn = mddir_radar_num_v3(DISPLAY_DIR, radar);
    g_assert_cmpint(rn, >=, 0);

    info[0] = '\0';
    t = d_mddir_file_info_v3(DISPLAY_DIR, rn, 0.0, TIME_NEAREST, LATEST_VERSION,
                             &ver, info, fname);
    if (!*info)
        return FALSE;
    (void)t;
    g_strlcpy(name, fname, cap);
    return TRUE;
}

static void check_dir(const char *label, const char *dir)
{
    char ed[256] = "", di[256] = "";
    GPtrArray *files = teg_list_dir(dir);
    gchar *names = teg_join_names(files);

    g_assert_true(editor_pick(dir, ed, sizeof(ed)));
    g_assert_true(display_pick(dir, di, sizeof(di)));
    g_message("[dup_pick:%s] editor request version %ld; dir holds [%s]; editor picks '%s', display picks '%s'",
              label, solo_return_wwptr(0)->sweep->version_num, names, ed, di);
    TEG_CHECK(!strcmp(ed, di),
              "%s: the editor reads '%s' but the display shows '%s' "
              "(same time, same directory)", label, ed, di);
    g_free(names);
    g_ptr_array_unref(files);
}

static void pick_action(GtkWidget *main_window, gpointer user_data)
{
    gchar *cf1 = g_build_filename(teg_fixture_root(), "ground", "cf1", NULL);
    gchar *cf2 = g_build_filename(teg_fixture_root(), "ground", "cf2", NULL);
    gchar *f1 = teg_first_file(cf1, NULL);
    gchar *f2 = teg_first_file(cf2, NULL);
    char *a = g_dir_make_tmp("soloiv_i25a_XXXXXX", NULL);
    char *b = g_dir_make_tmp("soloiv_i25b_XXXXXX", NULL);

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    /* a: CfRadial-1 created first, then CfRadial-2 */
    copy_file(cf1, f1, a);
    g_usleep(20000);
    copy_file(cf2, f2, a);
    /* b: the other way round */
    copy_file(cf2, f2, b);
    g_usleep(20000);
    copy_file(cf1, f1, b);

    check_dir("cf1-then-cf2", a);
    check_dir("cf2-then-cf1", b);

    teg_rm_tree(a);
    teg_rm_tree(b);
    g_free(a);
    g_free(b);
    g_free(f1);
    g_free(f2);
    g_free(cf1);
    g_free(cf2);
}

int main(int argc, char *argv[])
{
    int rc;

    g_test_init(&argc, &argv, NULL);
    rc = test_app_runner_run("org.lrose.soloiv.test.dupepick", pick_action, NULL);
    return rc ? rc : (teg_failures != 0);
}
