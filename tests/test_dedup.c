#include "omi/dedup.h"
#include "check.h"

#define S1 0xA1A1u   /* an arbitrary sender session (one boot) */
#define S2 0xB2B2u   /* the same sender after a reboot */

static void test_basic(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 1, S1, 1) == true);   /* first from originator 1 */
    CHECK(omi_dedup_accept(&d, 1, S1, 1) == false);  /* duplicate of highest */
    CHECK(omi_dedup_accept(&d, 1, S1, 2) == true);   /* next */
    CHECK(omi_dedup_accept(&d, 1, S1, 2) == false);  /* duplicate again */
}

static void test_out_of_order_within_window(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 5, S1, 10) == true);
    CHECK(omi_dedup_accept(&d, 5, S1, 13) == true);  /* jump forward, still in window */
    CHECK(omi_dedup_accept(&d, 5, S1, 11) == true);  /* late arrival, first time */
    CHECK(omi_dedup_accept(&d, 5, S1, 12) == true);  /* late arrival, first time */
    CHECK(omi_dedup_accept(&d, 5, S1, 11) == false); /* now a duplicate */
    CHECK(omi_dedup_accept(&d, 5, S1, 13) == false); /* duplicate of former highest */
}

static void test_too_old(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 2, S1, 100) == true);
    CHECK(omi_dedup_accept(&d, 2, S1, 100 - OMI_DEDUP_WINDOW - 1) == false); /* beyond window */
    CHECK(omi_dedup_accept(&d, 2, S1, 100 - OMI_DEDUP_WINDOW) == true);      /* window edge, new */
}

static void test_originators_independent(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 7, S1, 50) == true);
    CHECK(omi_dedup_accept(&d, 8, S1, 50) == true);   /* same seq, different originator */
    CHECK(omi_dedup_accept(&d, 7, S1, 50) == false);  /* only originator 7's is a dup */
    CHECK(omi_dedup_accept(&d, 8, S1, 51) == true);
}

/* THE RECONNECT CASE: a sender reboots, its seq restarts at 0. Before sessions the window read
 * that as stale frames and muted the node until seq climbed past the old highest. */
static void test_reboot_reconnects(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    for (uint32_t q = 0; q < 5000; q++) {                       /* a long pre-reboot run */
        CHECK(omi_dedup_accept(&d, 9, S1, q) == true);
    }
    /* Reboot: new session, seq from 0. The first SWITCH-1 frames prove the switch, then flow. */
    for (int i = 0; i < OMI_DEDUP_SESSION_SWITCH - 1; i++) {
        CHECK(omi_dedup_accept(&d, 9, S2, (uint32_t)i) == false);
    }
    CHECK(omi_dedup_accept(&d, 9, S2, OMI_DEDUP_SESSION_SWITCH - 1) == true);   /* adopted */
    for (uint32_t q = OMI_DEDUP_SESSION_SWITCH; q < 100; q++) {
        CHECK(omi_dedup_accept(&d, 9, S2, q) == true);          /* new stream flows normally */
    }
    /* The old session's frames are now the stale ones. A lone straggler must not switch back. */
    CHECK(omi_dedup_accept(&d, 9, S1, 4999) == false);
    CHECK(omi_dedup_accept(&d, 9, S2, 100) == true);            /* live session unaffected */
}

/* One replayed/stray frame from another session must not reset a live window: the switch needs
 * OMI_DEDUP_SESSION_SWITCH *consecutive* frames, and any live-session frame cancels it. */
static void test_session_switch_needs_consecutive(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 3, S1, 500) == true);
    CHECK(omi_dedup_accept(&d, 3, S2, 0) == false);   /* candidate run = 1 */
    CHECK(omi_dedup_accept(&d, 3, S1, 501) == true);  /* live frame cancels the pending switch */
    CHECK(omi_dedup_accept(&d, 3, S2, 1) == false);   /* run restarts at 1 */
    CHECK(omi_dedup_accept(&d, 3, S2, 2) == false);   /* run = 2, still short of 3 */
    CHECK(omi_dedup_accept(&d, 3, S1, 502) == true);  /* cancelled again — window intact */
    CHECK(omi_dedup_accept(&d, 3, S1, 502) == false); /* proof: still the same window */

    /* A third session interleaved with the second also fails to accumulate a run. */
    CHECK(omi_dedup_accept(&d, 3, S2, 3) == false);
    CHECK(omi_dedup_accept(&d, 3, 0xC3C3u, 3) == false);   /* different candidate → run resets */
    CHECK(omi_dedup_accept(&d, 3, S2, 4) == false);
    CHECK(omi_dedup_accept(&d, 3, S1, 503) == true);       /* live session still owns the window */
}

/* Sessions are per-originator: one node rebooting must not disturb another's window. */
static void test_session_per_originator(void)
{
    omi_dedup d;
    omi_dedup_init(&d);

    CHECK(omi_dedup_accept(&d, 10, S1, 200) == true);
    CHECK(omi_dedup_accept(&d, 11, S1, 200) == true);
    for (int i = 0; i < OMI_DEDUP_SESSION_SWITCH - 1; i++) {
        CHECK(omi_dedup_accept(&d, 10, S2, (uint32_t)i) == false);
    }
    CHECK(omi_dedup_accept(&d, 10, S2, OMI_DEDUP_SESSION_SWITCH - 1) == true);   /* 10 rebooted */
    CHECK(omi_dedup_accept(&d, 11, S1, 201) == true);   /* 11 carries on untouched */
    CHECK(omi_dedup_accept(&d, 11, S1, 200) == false);  /* and keeps its replay window */
}

int main(void)
{
    test_basic();
    test_out_of_order_within_window();
    test_too_old();
    test_originators_independent();
    test_reboot_reconnects();
    test_session_switch_needs_consecutive();
    test_session_per_originator();
    return TEST_RESULT();
}
