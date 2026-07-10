#include "omi/dedup.h"
#include "check.h"

static void test_basic(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 1, 1) == true);   /* first from originator 1 */
    CHECK(omi_dedup_accept(&d, 1, 1) == false);  /* duplicate of highest */
    CHECK(omi_dedup_accept(&d, 1, 2) == true);   /* next */
    CHECK(omi_dedup_accept(&d, 1, 2) == false);  /* duplicate again */
}

static void test_out_of_order_within_window(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 5, 10) == true);
    CHECK(omi_dedup_accept(&d, 5, 13) == true);  /* jump forward, still in window */
    CHECK(omi_dedup_accept(&d, 5, 11) == true);  /* late arrival, first time */
    CHECK(omi_dedup_accept(&d, 5, 12) == true);  /* late arrival, first time */
    CHECK(omi_dedup_accept(&d, 5, 11) == false); /* now a duplicate */
    CHECK(omi_dedup_accept(&d, 5, 13) == false); /* duplicate of former highest */
}

static void test_too_old(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 2, 100) == true);
    CHECK(omi_dedup_accept(&d, 2, 100 - OMI_DEDUP_WINDOW - 1) == false); /* beyond window */
    CHECK(omi_dedup_accept(&d, 2, 100 - OMI_DEDUP_WINDOW) == true);      /* window edge, new */
}

static void test_originators_independent(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 7, 50) == true);
    CHECK(omi_dedup_accept(&d, 8, 50) == true);   /* same seq, different originator */
    CHECK(omi_dedup_accept(&d, 7, 50) == false);  /* only originator 7's is a dup */
    CHECK(omi_dedup_accept(&d, 8, 51) == true);
}

int main(void)
{
    test_basic();
    test_out_of_order_within_window();
    test_too_old();
    test_originators_independent();
    return TEST_RESULT();
}
