/*
 * test_crackers_bounds -- crackers() and piraq_crackers() must not read past
 * the end of their conversion table.
 *
 * Both byte-swap loops advance `row` to the next table row at the bottom of
 * each iteration and dereference it to compute the next source/destination
 * pointers, including after the last item. With a table that ends exactly at
 * its last row (as every static table in dd_crackers.c does), that is a one-
 * row overread. The legacy DORADE reader hits it on every header it cracks.
 *
 * The table here is heap-allocated at its exact size, so the debug-asan preset
 * reports the overread; the default preset checks the swapped values.
 */

#include <glib.h>
#include <string.h>
#include <s2_protos.h>

enum { NCOL = 7, NITEMS = 2 };
/* columns: offs, id, size, dim, rpt, skp, sparc ; id 2 = short */

static int *make_table(void)
{
    static const int rows[NITEMS][NCOL] = {
        { 0, 2, 2, 1, 1, 1, 0 },
        { 2, 2, 2, 1, 1, 1, 2 },
    };
    int *tbl = g_new(int, NITEMS * NCOL);
    memcpy(tbl, rows, sizeof(rows));
    return tbl;
}

static void check_swapped(const unsigned char *dst)
{
    g_assert_cmpuint(dst[0], ==, 0x02);
    g_assert_cmpuint(dst[1], ==, 0x01);
    g_assert_cmpuint(dst[2], ==, 0x04);
    g_assert_cmpuint(dst[3], ==, 0x03);
}

static void test_crackers(void)
{
    unsigned char src[4] = { 0x01, 0x02, 0x03, 0x04 }, dst[4] = { 0 };
    int *tbl = make_table();
    crackers((char *)src, (char *)dst, NITEMS, NCOL, tbl, 0, 6, 4);
    check_swapped(dst);
    g_free(tbl);
}

static void test_piraq_crackers(void)
{
    /* piraq_crackers realigns without swapping: shorts are copied as-is */
    unsigned char src[4] = { 0x01, 0x02, 0x03, 0x04 }, dst[4] = { 0 };
    int *tbl = make_table();
    piraq_crackers((char *)src, (char *)dst, NITEMS, NCOL, tbl, 0, 6, 4);
    g_assert_cmpmem(dst, 4, src, 4);
    g_free(tbl);
}

/* A 4-byte item (float/int/long in the 32-bit-era tables) must copy 4 bytes,
 * not sizeof(long) == 8 on LP64: the destination here is exactly 4 bytes. */
static void test_piraq_crackers_4byte(void)
{
    static const int rows[1][NCOL] = { { 0, 4, 4, 1, 1, 1, 0 } };
    unsigned char src[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    unsigned char *dst = g_malloc0(4);
    int *tbl = g_new(int, NCOL);
    memcpy(tbl, rows, sizeof(rows));
    piraq_crackers((char *)src, (char *)dst, 1, NCOL, tbl, 0, 6, 4);
    g_assert_cmpmem(dst, 4, src, 4);
    g_free(tbl);
    g_free(dst);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/crackers/no-table-overread", test_crackers);
    g_test_add_func("/crackers/piraq-no-table-overread", test_piraq_crackers);
    g_test_add_func("/crackers/piraq-4byte-item-copies-4", test_piraq_crackers_4byte);
    return g_test_run();
}
