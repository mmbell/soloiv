/* test_cfac_parse.c
 *
 * Issue #29: reading a correction-factor (cfac) file aborted on macOS, on the
 * first line that was not a comment. Checks the text parser and the
 * "RADAR > file RADAR > file" list, without the GUI:
 *
 *   - every one of the 16 factors goes to its own member,
 *   - factors left out of the file are zero (the newer, short format),
 *   - comments, CRLF, long lines and lines of many words are harmless,
 *   - a list longer than 256 characters is read in full,
 *   - the radar is matched by the 8 characters soloiv keeps of its name, also
 *     when the list gives the longer CfRadial instrument name,
 *   - a radar the list does not name is reported as such.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "dd_general_info.h"
#include "s2_protos.h"

static char *g_dir;

static char *put(const char *name, const char *text)
{
    char *p = g_build_filename(g_dir, name, NULL);
    g_assert_true(g_file_set_contents(p, text, -1, NULL));
    return p;
}

static int absorb(const char *list, const char *radar, struct correction_d *c)
{
    char *l = g_strdup(list), *r = g_strdup(radar);
    int rc;
    memset(c, 0, sizeof(*c));
    rc = dd_absorb_cfac(l, r, c);
    g_free(l);
    g_free(r);
    return rc;
}

#define NEAR(a, b) g_assert_cmpfloat_with_epsilon((a), (b), 1e-5)

static void test_all_sixteen(void)
{
    struct correction_d c;
    char *f = put("all",
        "azimuth_corr = 1\nelevation_corr = 2\nrange_delay_corr = 3\n"
        "longitude_corr = 4\nlatitude_corr = 5\npressure_alt_corr = 6\n"
        "radar_alt_corr = 7\new_gndspd_corr = 8\nns_gndspd_corr = 9\n"
        "vert_vel_corr = 10\nheading_corr = 11\nroll_corr = 12\n"
        "pitch_corr = 13\ndrift_corr = 14\nrot_angle_corr = 15\n"
        "tilt_corr = 16\n");
    char *l = g_strdup_printf("RADAR-X > %s", f);
    const float *v = &c.azimuth_corr;
    int i;
    g_assert_cmpint(absorb(l, "RADAR-X", &c), ==, 1);
    for (i = 0; i < 16; i++) NEAR(v[i], i + 1);
    g_free(l);
    g_free(f);
}

/* the G-IV files: five factors, the rest left out */
static void test_short_format(void)
{
    struct correction_d c;
    char *f = put("cfac.ma",
        "range_delay_corr = -120.0\npitch_corr       =    0.42\n"
        "drift_corr       =   -0.53\nrot_angle_corr   =    0.15\n"
        "tilt_corr        =   -1.22");             /* no final newline */
    char *l = g_strdup_printf("noaa1-ma > %s", f);
    const float *v = &c.azimuth_corr;
    int i, nonzero = 0;
    g_assert_cmpint(absorb(l, "noaa1-ma", &c), ==, 1);
    NEAR(c.range_delay_corr, -120.0);
    NEAR(c.pitch_corr, 0.42);
    NEAR(c.drift_corr, -0.53);
    NEAR(c.rot_angle_corr, 0.15);
    NEAR(c.tilt_corr, -1.22);
    for (i = 0; i < 16; i++) nonzero += v[i] != 0;
    g_assert_cmpint(nonzero, ==, 5);
    g_free(l);
    g_free(f);
}

static void test_odd_lines(void)
{
    struct correction_d c;
    GString *s = g_string_new("# comment = 9\n! another\n\n\r\n");
    char *f, *l;
    int i;
    g_string_append(s, "pitch_corr = 1.5\r\n  tilt_corr=-2.5\r\n");
    /* more words, and more characters, than the old fixed arrays held */
    g_string_append(s, "roll_corr = 0.25 ");
    for (i = 0; i < 200; i++) g_string_append(s, "word ");
    g_string_append(s, " tilt_corr = 99\nheading_corr = abc\n"
                       "no_such_corr = 3\ndrift_corr\n");
    f = put("odd", s->str);
    l = g_strdup_printf("X > %s", f);
    g_assert_cmpint(absorb(l, "X", &c), ==, 1);
    NEAR(c.pitch_corr, 1.5);
    NEAR(c.tilt_corr, -2.5);
    NEAR(c.roll_corr, 0.25);
    NEAR(c.heading_corr, 0);
    NEAR(c.drift_corr, 0);
    g_string_free(s, TRUE);
    g_free(l);
    g_free(f);
}

static void test_list(void)
{
    struct correction_d c;
    char *ma = put("a.ma", "tilt_corr = 1\n"), *sl = put("a.sl", "tilt_corr = 2\n");
    GString *l = g_string_new("");
    int i;
    for (i = 0; i < 40; i++)
        g_string_append_printf(l, "OTHER%02d > /no/such/file/%040d ", i, i);
    g_assert_cmpint(absorb(l->str, "noaa1-ma", &c), ==, 0);
    NEAR(c.tilt_corr, 0);
    g_string_append_printf(l, "noaa1-master > %s noaa1-slave > %s", ma, sl);
    g_assert_cmpint(absorb(l->str, "noaa1-ma", &c), ==, 1);
    NEAR(c.tilt_corr, 1);
    g_assert_cmpint(absorb(l->str, "noaa1-sl", &c), ==, 1);
    NEAR(c.tilt_corr, 2);
    /* soloii's documented way to zero the corrections */
    g_assert_cmpint(absorb("CLEAR_CORR", "noaa1-sl", &c), ==, 1);
    NEAR(c.tilt_corr, 0);
    g_string_free(l, TRUE);
    g_free(ma);
    g_free(sl);
}

int main(int argc, char *argv[])
{
    int rc;
    const char *n;
    GDir *d;
    g_test_init(&argc, &argv, NULL);
    g_dir = g_dir_make_tmp("soloiv_cfac_XXXXXX", NULL);
    g_test_add_func("/cfac/all-sixteen", test_all_sixteen);
    g_test_add_func("/cfac/short-format", test_short_format);
    g_test_add_func("/cfac/odd-lines", test_odd_lines);
    g_test_add_func("/cfac/list", test_list);
    rc = g_test_run();
    d = g_dir_open(g_dir, 0, NULL);
    while ((n = g_dir_read_name(d))) {
        char *p = g_build_filename(g_dir, n, NULL);
        g_remove(p);
        g_free(p);
    }
    g_dir_close(d);
    g_rmdir(g_dir);
    return rc;
}
