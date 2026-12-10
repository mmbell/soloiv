/* test_edit_dorade_scale_guard.c
 *
 * An edit to a DORADE sweep goes through the Radx DORADE writer, which
 * re-packs EVERY field as 16-bit with a scale chosen from the field's name
 * (0.01 by default; 0.0001 rho/ncp/sqi, 0.001 kdp, 0.02 phi) and bias 0, and
 * the result replaces the original file. For the usual soloii/Radx DORADE
 * scales that is lossless, but a field stored any other way would silently
 * lose precision or range -- in fields the user never edited.
 *
 * So the in-place write must refuse when a field's packing differs from what
 * the writer will produce: the file stays byte-for-byte unchanged and the user
 * is told which field, and how to edit it with the native DORADE writer
 * (SOLOIV_DORADE_LEGACY=1).
 *
 * The fixture is a private copy of the ground DORADE sweep with DBZ's PARM
 * parameter_scale patched from 100 to 10 (a 0.1 dB quantum); the edit is to
 * VEL, so the refusal is about an UNEDITED field.
 *
 * cwd = tests/fixtures; main() stages a private copy and chdirs into it.
 */

#include "test_edit_gui.h"

#define PARM_NAME_OFF   8     /* parameter_name[8] */
#define PARM_SCALE_OFF  92    /* float parameter_scale */

static char *g_tmpdir;
static char *g_orig;
static gchar *g_before;
static gsize g_before_len;

/* Patch the parameter_scale of PARM block `field` (DORADE files are big-
 * endian as written by Radx/soloii); returns the number of blocks patched. */
static int patch_parm_scale(const char *path, const char *field, float scale)
{
    gchar *buf = NULL;
    gsize len = 0, i;
    int n = 0;

    g_assert_true(g_file_get_contents(path, &buf, &len, NULL));
    for (i = 0; i + PARM_SCALE_OFF + 4 <= len; i++) {
        if (memcmp(buf + i, "PARM", 4) != 0) continue;
        if (strncmp(buf + i + PARM_NAME_OFF, field, 8) != 0 ||
            (strlen(field) < 8 && buf[i + PARM_NAME_OFF + strlen(field)] != '\0'
             && buf[i + PARM_NAME_OFF + strlen(field)] != ' '))
            continue;
        {
            guint32 bits, be;
            float old;
            memcpy(&be, buf + i + PARM_SCALE_OFF, 4);
            bits = GUINT32_FROM_BE(be);
            memcpy(&old, &bits, 4);
            g_assert_cmpfloat(old, ==, 100.0f);   /* the fixture's scale */
            memcpy(&bits, &scale, 4);
            be = GUINT32_TO_BE(bits);
            memcpy(buf + i + PARM_SCALE_OFF, &be, 4);
            n++;
        }
    }
    g_assert_true(g_file_set_contents(path, buf, len, NULL));
    g_free(buf);
    return n;
}

static void guard_action(GtkWidget *main_window, gpointer user_data)
{
    gchar *msgs, *path, *after = NULL;
    gsize alen = 0;
    GPtrArray *files;

    (void)main_window;
    (void)user_data;
    test_app_runner_pump(20);

    msgs = teg_do_it_msgs(0, "assign-value of 63.0 in VEL\n");

    TEG_CHECK(strstr(msgs, "DBZ") != NULL,
              "no message naming the field whose scale the DORADE writer "
              "would change; popups: %s", msgs);
    TEG_CHECK(strstr(msgs, "SOLOIV_DORADE_LEGACY") != NULL,
              "the message does not say how to edit the file natively: %s",
              msgs);
    g_free(msgs);

    path = g_build_filename(g_tmpdir, g_orig, NULL);
    g_assert_true(g_file_get_contents(path, &after, &alen, NULL));
    TEG_CHECK(alen == g_before_len && !memcmp(after, g_before, alen),
              "'%s' was rewritten although the DORADE writer cannot keep "
              "DBZ's scale", g_orig);
    g_free(after);
    g_free(path);

    files = teg_list_dir(g_tmpdir);
    TEG_CHECK(files->len == 1, "the refused edit left %u files", files->len);
    g_ptr_array_unref(files);
    test_app_runner_pump(10);
}

int main(int argc, char *argv[])
{
    gchar *path;
    int rc;

    g_test_init(&argc, &argv, NULL);
    g_tmpdir = teg_stage_copy("ground/dorade");
    g_orig = teg_first_file(g_tmpdir, "swp.");
    g_assert_nonnull(g_orig);
    path = g_build_filename(g_tmpdir, g_orig, NULL);
    g_assert_cmpint(patch_parm_scale(path, "DBZ", 10.0f), ==, 1);
    g_assert_true(g_file_get_contents(path, &g_before, &g_before_len, NULL));
    g_free(path);
    teg_enter(g_tmpdir);

    rc = test_app_runner_run("org.lrose.soloiv.test.doradescaleguard",
                             guard_action, NULL);
    teg_enter("/");
    teg_rm_tree(g_tmpdir);
    return rc ? rc : (teg_failures != 0);
}
