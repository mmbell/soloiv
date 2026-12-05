/* test_edit_gui.h
 *
 * Shared helpers for the issue #25 edit write-path tests. Header-only
 * (static functions) so each test stays one executable.
 *
 * The helpers drive the real GUI path of an edit: open the Editor widget,
 * type the for-each-ray commands into its text view, and click the
 * "OK Do It!" button (which runs sii_edit_menu_cb / EDIT_DO_IT -> the
 * se_process_data / dd_edd / rio_write_* chain). They also read a sweep file
 * back from disk through the rio reader, bypassing the read cache, so
 * assertions see what was really written.
 *
 * Include after the usual dorade/dd/radar_io headers (see the tests).
 */

#ifndef TEST_EDIT_GUI_H
#define TEST_EDIT_GUI_H

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "dd_general_info.h"
#include "radar_io.h"
#include "solo_window_structs.h"
#include "sed_shared_structs.h"
#include "solo_editor_structs.h"
#include "test_app_runner.h"
#include "soloii.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

/* A failed check is reported and remembered, but the test keeps going so
 * one run lists every broken property. main() returns teg_failures != 0. */
static int teg_failures = 0;

#define TEG_CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            gchar *teg_m_ = g_strdup_printf(__VA_ARGS__); \
            g_printerr("CHECK FAILED (%s:%d): %s -- %s\n", \
                       __FILE__, __LINE__, #cond, teg_m_); \
            g_free(teg_m_); \
            teg_failures++; \
        } \
    } while (0)

/* The scratch window the readers load through (not a displayed frame). */
#define TEG_SCRATCH_WIN 6

/* ------------------------------------------------------------------ */
/*  Staging: private temp dir holding a copy of a fixture             */
/* ------------------------------------------------------------------ */

static const char *teg_fixture_root(void)
{
    const char *e = g_getenv("SOLOIV_FIXTURE_DIR");
    return (e && *e) ? e : SOLOIV_FIXTURE_DIR;
}

/* Copy every regular file of <fixture_root>/<rel> into a new temp dir and
 * return the dir (g_free). */
static char *teg_stage_copy(const char *rel)
{
    gchar *src = g_build_filename(teg_fixture_root(), rel, NULL);
    char *tmp = g_dir_make_tmp("soloiv_i25_XXXXXX", NULL);
    GDir *d = g_dir_open(src, 0, NULL);
    const char *name;

    g_assert_nonnull(tmp);
    g_assert_nonnull(d);
    while ((name = g_dir_read_name(d))) {
        gchar *from = g_build_filename(src, name, NULL);
        gchar *to = g_build_filename(tmp, name, NULL);
        gchar *buf = NULL;
        gsize len = 0;
        if (g_file_test(from, G_FILE_TEST_IS_REGULAR)) {
            g_assert_true(g_file_get_contents(from, &buf, &len, NULL));
            g_assert_true(g_file_set_contents(to, buf, len, NULL));
            g_free(buf);
        }
        g_free(from);
        g_free(to);
    }
    g_dir_close(d);
    g_free(src);
    return tmp;
}

/* Sorted names of the visible files in dir (GPtrArray of char*, free-func
 * g_free). */
static GPtrArray *teg_list_dir(const char *dir)
{
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *name;
    g_assert_nonnull(d);
    while ((name = g_dir_read_name(d)))
        if (name[0] != '.')
            g_ptr_array_add(a, g_strdup(name));
    g_dir_close(d);
    g_ptr_array_sort_values(a, (GCompareFunc)g_strcmp0);
    return a;
}

static gchar *teg_join_names(GPtrArray *a)
{
    GString *s = g_string_new("");
    guint i;
    for (i = 0; i < a->len; i++)
        g_string_append_printf(s, "%s%s", i ? ", " : "",
                               (char *)g_ptr_array_index(a, i));
    return g_string_free(s, FALSE);
}

/* chdir into the staged dir (the app discovers frame 0's sweep from cwd,
 * exactly like running ../build/perusal/soloiv from a data directory). */
static void teg_enter(const char *dir)
{
    g_assert_cmpint(chdir(dir), ==, 0);
}

static void teg_rm_tree(const char *dir)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *name;
    if (d) {
        while ((name = g_dir_read_name(d))) {
            gchar *p = g_build_filename(dir, name, NULL);
            g_remove(p);
            g_free(p);
        }
        g_dir_close(d);
    }
    g_rmdir(dir);
}

/* ------------------------------------------------------------------ */
/*  Reading a sweep back from disk                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int nrays, ncells;
    float bad;
    float *v;       /* nrays * ncells physical values */
    float *rng;     /* ncells gate ranges, meters */
} TegSweep;

/* Read one field of one sweep of dir/file straight from disk (the rio read
 * cache is dropped first). Returns NULL if the file cannot be read or the
 * field is not in it. */
static TegSweep *teg_read_field(const char *dir, const char *file,
                                const char *field, int sweep)
{
    struct dd_general_info *dgi = dd_window_dgi(TEG_SCRATCH_WIN);
    TegSweep *s;
    gchar *dslash = g_strdup_printf("%s/", dir);
    int r, nrays, nc, fn, ndx, g1, n, i;
    float bad;

    rio_invalidate_read(dgi);
    g_strlcpy(dgi->directory_name, dslash, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = CFRADIAL_FMT;
    dgi->rio_req_sweep = sweep;
    g_free(dslash);

    nrays = dd_absorb_header_info(dgi);
    if (nrays < 1)
        return NULL;
    fn = dd_find_field(dgi, (char *)field);
    if (fn < 0)
        return NULL;
    nc = dgi->dds->celv->number_cells;
    g_assert_cmpint(nc, <=, 8192);

    s = g_new0(TegSweep, 1);
    s->nrays = nrays;
    s->ncells = nc;
    s->v = g_new(float, (gsize)nrays * nc);
    s->rng = g_new(float, nc);
    for (i = 0; i < nc; i++)
        s->rng[i] = dgi->dds->celvc->dist_cells[i];
    for (r = 0; r < nrays; r++) {
        if (dd_absorb_ray_info(dgi) < 1) {
            s->nrays = r;
            break;
        }
        ndx = fn; g1 = 1; n = nc;
        dd_givfld(dgi, &ndx, &g1, &n, s->v + (gsize)r * nc, &bad);
        s->bad = bad;
    }
    rio_invalidate_read(dgi);
    return s;
}

static void teg_sweep_free(TegSweep *s)
{
    if (!s) return;
    g_free(s->v);
    g_free(s->rng);
    g_free(s);
}

static gboolean teg_is_bad(const TegSweep *s, int ray, int gate)
{
    return s->v[(gsize)ray * s->ncells + gate] == s->bad;
}

/* ------------------------------------------------------------------ */
/*  Driving the Editor widget                                         */
/* ------------------------------------------------------------------ */

static GtkWidget *teg_find_button(GtkWidget *root, const char *label)
{
    GtkWidget *c, *hit;
    if (GTK_IS_BUTTON(root)) {
        const char *l = gtk_button_get_label(GTK_BUTTON(root));
        if (l && strstr(l, label))
            return root;
    }
    for (c = gtk_widget_get_first_child(root); c;
         c = gtk_widget_get_next_sibling(c))
        if ((hit = teg_find_button(c, label)))
            return hit;
    return NULL;
}

/* First editable GtkTextView in tree order: the for-each-ray command box. */
static GtkWidget *teg_find_fer_text(GtkWidget *root)
{
    GtkWidget *c, *hit;
    if (GTK_IS_TEXT_VIEW(root) &&
        gtk_text_view_get_editable(GTK_TEXT_VIEW(root)))
        return root;
    for (c = gtk_widget_get_first_child(root); c;
         c = gtk_widget_get_next_sibling(c))
        if ((hit = teg_find_fer_text(c)))
            return hit;
    return NULL;
}

/* Collect and close any "SoloIV Message" popups (sii_message) raised by the
 * edit -- complaints such as "No sweep files in dir". Returns a g_malloc'd
 * string of their text (empty if none). */
static gchar *teg_collect_messages(void)
{
    GString *out = g_string_new("");
    GListModel *tl = gtk_window_get_toplevels();
    guint i, n = g_list_model_get_n_items(tl);
    GPtrArray *kill = g_ptr_array_new();

    for (i = 0; i < n; i++) {
        GtkWindow *w = g_list_model_get_item(tl, i);
        const char *t = gtk_window_get_title(w);
        if (t && !strcmp(t, "SoloIV Message")) {
            GtkWidget *box = gtk_window_get_child(w), *c;
            for (c = gtk_widget_get_first_child(box); c;
                 c = gtk_widget_get_next_sibling(c))
                if (GTK_IS_LABEL(c))
                    g_string_append_printf(out, "[%s] ",
                                           gtk_label_get_text(GTK_LABEL(c)));
            g_ptr_array_add(kill, w);
        }
        g_object_unref(w);
    }
    for (i = 0; i < kill->len; i++)
        gtk_window_destroy(g_ptr_array_index(kill, i));
    g_ptr_array_free(kill, TRUE);
    return g_string_free(out, FALSE);
}

/* Open the Editor for `frame`, type `fer_text` into its for-each-ray box
 * and click "OK Do It!". The Editor (and its widgets) is created once.
 * Returns the text of the message popups the Do It raised (g_free), which
 * are closed. */
static gchar *teg_do_it_msgs(int frame, const char *fer_text)
{
    GtkWidget *win, *text, *button;
    GtkTextBuffer *buf;

    show_edit_widget(NULL, GINT_TO_POINTER(frame));
    test_app_runner_pump(20);

    win = sii_get_widget_ptr(frame, FRAME_EDITOR);
    g_assert_nonnull(win);
    text = teg_find_fer_text(win);
    g_assert_nonnull(text);
    button = teg_find_button(win, "OK Do It");
    g_assert_nonnull(button);

    buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
    gtk_text_buffer_set_text(buf, fer_text, -1);

    /* "clicked" synchronously (gtk_widget_activate defers it by a timeout on
     * a realized button): runs sii_edit_menu_cb with EDIT_DO_IT. */
    g_signal_emit_by_name(button, "clicked");
    test_app_runner_pump(30);
    return teg_collect_messages();
}

/* teg_do_it_msgs, with any popup text just logged. */
static void teg_do_it(int frame, const char *fer_text)
{
    gchar *m = teg_do_it_msgs(frame, fer_text);
    if (*m)
        g_printerr("editor message popups after Do It: %s\n", m);
    g_free(m);
}

/* Name of the one non-hidden file in dir whose name starts with `prefix`
 * (or any file if prefix is NULL). Returns g_malloc'd name or NULL. */
static char *teg_first_file(const char *dir, const char *prefix)
{
    GPtrArray *a = teg_list_dir(dir);
    char *hit = NULL;
    guint i;
    for (i = 0; i < a->len && !hit; i++) {
        const char *nm = g_ptr_array_index(a, i);
        if (!prefix || g_str_has_prefix(nm, prefix))
            hit = g_strdup(nm);
    }
    g_ptr_array_unref(a);
    return hit;
}

#endif /* TEST_EDIT_GUI_H */
