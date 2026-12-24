/* test_boundary_files.c
 *
 * Boundaries must survive saving and loading. struct boundary_header is
 * written to disk as it is; with 64-bit longs in it the reader, which takes
 * the record size from the 4 bytes after the name, found 0 there and looped
 * for ever -- on every saved boundary and on "previous boundary".
 *
 *   1. save two boundaries, clear, load: the same points;
 *   2. the file is the original soloii layout: 76-byte headers, 128-byte
 *      points;
 *   3. the other byte order, and the 128-byte headers written by earlier
 *      64-bit builds, load too;
 *   4. a truncated file, a zero or an absurd record size, or no file at all
 *      end with a message.
 *
 * Every load runs under alarm(): the failure mode is a hang.
 */

#include "test_edit_gui.h"
#include <unistd.h>

#define NB 2
static const double pts[NB][4][2] = {
    { { 8, -7 }, { 20, -7 }, { 20, 10 }, { 8, 10 } },
    { { -30, 5 }, { -12, 5 }, { -12.5, 25 }, { -31, 24 } },
};
static char *g_dir;

static int count_points(void)
{
    struct one_boundary *ob = return_se_bnd_struct()->first_boundary;
    int n = 0;
    for (; ob; ob = ob->next) n += ob->num_points;
    return n;
}

static void check(const char *what)
{
    struct one_boundary *ob = return_se_bnd_struct()->first_boundary;
    int b, i;

    for (b = 0; b < NB; b++, ob = ob->next) {
        struct bnd_point_mgmt *bpm;
        TEG_CHECK(ob && ob->num_points == 4, "%s: boundary %d has %d points",
                  what, b, ob ? ob->num_points : -1);
        if (!ob) return;
        for (i = 0, bpm = ob->top_bpm; i < 4 && bpm; i++, bpm = bpm->next)
            TEG_CHECK(labs(bpm->x - lround(pts[b][i][0] * 1000)) <= 2 &&
                      labs(bpm->y - lround(pts[b][i][1] * 1000)) <= 2,
                      "%s: boundary %d point %d is (%ld, %ld)", what, b, i,
                      (long)bpm->x, (long)bpm->y);
    }
}

/* clear everything, then load `buf` the way the file reader does */
static void load(const char *buf, int len)
{
    char *copy = g_memdup2(buf, len);       /* exact size, for ASan */
    se_clr_all_bnds();
    alarm(10);
    se_unpack_bnd_buf(copy, len);
    alarm(0);
    g_free(copy);
}

static void put32(char *p, gint32 v) { memcpy(p, &v, 4); }
static void rev(char *p, int n)
{
    int i;
    for (i = 0; i < n / 2; i++) {
        char c = p[i]; p[i] = p[n - 1 - i]; p[n - 1 - i] = c;
    }
}

/* the same file from a machine of the other byte order */
static char *swapped(const char *buf, int len)
{
    char *s = g_memdup2(buf, len);
    int at = 0, i, n;

    for (; at < len; at += n) {
        if (!memcmp(s + at, "BDHD", 4)) {
            n = 76;
            for (i = 4; i < 44; i += 4) rev(s + at + i, 4);
            rev(s + at + 72, 4);
        } else {
            n = 128;
            rev(s + at + 4, 4);
            for (i = 8; i < 48; i += 8) rev(s + at + i, 8);
            for (i = 48; i < 112; i += 4) rev(s + at + i, 4);
        }
    }
    return s;
}

/* the same file with the headers as earlier 64-bit builds wrote them */
static GByteArray *wide(const char *buf, int len)
{
    GByteArray *w = g_byte_array_new();
    int at = 0, i;

    while (at < len) {
        if (!memcmp(buf + at, "BDHD", 4)) {
            guint8 h[128] = { 0 };
            for (i = 0; i < 11; i++) {
                gint32 v;
                gint64 v64;
                memcpy(&v, buf + at + (i < 10 ? 4 + 4 * i : 72), 4);
                v64 = i ? v : 128;
                memcpy(h + (i < 10 ? 8 + 8 * i : 120), &v64, 8);
            }
            memcpy(h, "BDHD", 4);
            memcpy(h + 88, buf + at + 44, 28);
            g_byte_array_append(w, h, 128);
            at += 76;
        } else {
            g_byte_array_append(w, (const guint8 *)buf + at, 128);
            at += 128;
        }
    }
    return w;
}

static void action(GtkWidget *main_window, gpointer user_data)
{
    struct boundary_stuff *sebs = return_se_bnd_struct();
    struct one_boundary *ob;
    char *file, *path, *buf, *s, *m;
    GByteArray *w;
    gsize len;
    int b, i;

    (void)main_window;
    (void)user_data;
    show_edit_widget(NULL, GINT_TO_POINTER(0));
    test_app_runner_pump(20);

    for (b = 0; b < NB; b++) {
        ob = b ? se_return_next_bnd() : sebs->current_boundary;
        for (i = 0; i < 4; i++) {
            struct solo_click_info sci;
            memset(&sci, 0, sizeof(sci));
            sci.x = lround(pts[b][i][0] * 1000);
            sci.y = lround(pts[b][i][1] * 1000);
            xse_add_bnd_pt(&sci, ob);
        }
    }
    check("as drawn");

    g_strlcpy(sebs->directory_text, g_dir, sizeof(sebs->directory_text));
    xse_save_bnd();
    file = teg_first_file(g_dir, "bnd.");
    TEG_CHECK(file != NULL, "no boundary file was written");
    if (!file) return;
    path = g_build_filename(g_dir, file, NULL);
    g_assert_true(g_file_get_contents(path, &buf, &len, NULL));
    TEG_CHECK(len == NB * (76 + 5 * 128), "the file has %d bytes", (int)len);

    se_clr_all_bnds();
    TEG_CHECK(count_points() == 0, "clearing left %d points", count_points());
    g_strlcpy(sebs->directory_text, g_dir, sizeof(sebs->directory_text));
    g_strlcpy(sebs->file_name_text, file, sizeof(sebs->file_name_text));
    alarm(10);
    TEG_CHECK(xse_absorb_bnd() == 0, "the saved file did not load");
    alarm(0);
    check("saved and loaded");

    s = swapped(buf, len);
    load(s, len);
    check("other byte order");
    g_free(s);
    w = wide(buf, len);
    load((char *)w->data, w->len);
    check("64-bit header");
    g_byte_array_free(w, TRUE);

    g_free(teg_collect_messages());
    load(buf, 76 + 3 * 128 + 50);
    test_app_runner_pump(5);
    m = teg_collect_messages();
    TEG_CHECK(count_points() == 2, "truncated: %d points", count_points());
    TEG_CHECK(strstr(m, "damaged") != NULL, "truncated: no message: %s", m);
    g_free(m);

    s = g_memdup2(buf, len);
    put32(s + 76 + 4, 0);
    load(s, len);
    TEG_CHECK(count_points() == 0, "size 0: %d points", count_points());
    put32(s + 76 + 4, 0x01010101);
    load(s, len);
    TEG_CHECK(count_points() == 0, "absurd size: %d points", count_points());
    put32(s + 4, 0);
    load(s, len);
    TEG_CHECK(count_points() == 0, "header size 0: %d points", count_points());
    g_free(s);
    load(buf, 5);

    /* an ordinary load still works after all that */
    load(buf, len);
    check("after damaged files");
    g_free(buf);
    g_free(path);
    g_free(file);
}

int main(int argc, char *argv[])
{
    int rc;

    g_test_init(&argc, &argv, NULL);
    g_dir = teg_stage_copy("ground/cf1");
    teg_enter(g_dir);
    rc = test_app_runner_run("org.lrose.soloiv.test.boundaryfiles", action,
                             NULL);
    teg_enter("/");
    teg_rm_tree(g_dir);
    return rc ? rc : (teg_failures != 0);
}
