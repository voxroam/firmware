/* link_stats: ELRS-style LQ over a 100-seq sliding window + RSSI aggregation. */
#include "omi/link_stats.h"
#include "check.h"

#define SES  0x0505u   /* a sender session (one boot) */
#define SES2 0x0606u   /* the same sender after a reboot */

int main(void)
{
    omi_link_stats s;

    /* Perfect stream → LQ 100 from the first frame (span grows with the stream). */
    omi_link_stats_init(&s);
    for (uint32_t q = 0; q < 250; q++) {
        CHECK(omi_link_stats_on_frame(&s, 0x34, SES, q, -50, q * 20000ull) == 0);
    }
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);
    CHECK(omi_link_stats_lq(&s, 0x99) == -1);   /* unknown originator */

    /* Drop every 5th frame → 20% loss → LQ 80 once the window is fully populated. */
    omi_link_stats_init(&s);
    for (uint32_t q = 0; q < 300; q++) {
        if (q % 5 == 4) continue;
        omi_link_stats_on_frame(&s, 0x34, SES, q, -50, q * 20000ull);
    }
    CHECK(omi_link_stats_lq(&s, 0x34) == 80);

    /* Gap larger than the window → only the newest frame survives in it. */
    omi_link_stats_init(&s);
    for (uint32_t q = 0; q < 100; q++) {
        omi_link_stats_on_frame(&s, 0x34, SES, q, -50, q * 20000ull);
    }
    omi_link_stats_on_frame(&s, 0x34, SES, 100 + OMI_LINK_WINDOW + 7, -50, 5000000ull);
    CHECK(omi_link_stats_lq(&s, 0x34) == 1);

    /* Late arrival inside the window fills its hole exactly once. */
    omi_link_stats_init(&s);
    omi_link_stats_on_frame(&s, 0x34, SES, 10, -50, 1);
    omi_link_stats_on_frame(&s, 0x34, SES, 12, -50, 2);   /* 11 missing */
    CHECK(omi_link_stats_lq(&s, 0x34) == 66);        /* 2 of 3 */
    omi_link_stats_on_frame(&s, 0x34, SES, 11, -50, 3);   /* late fill */
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);

    /* Sender restart (seq far below the window) resets to a fresh link, not garbage. */
    omi_link_stats_init(&s);
    for (uint32_t q = 1000; q < 1100; q++) {
        omi_link_stats_on_frame(&s, 0x34, SES, q, -50, q * 20000ull);
    }
    omi_link_stats_on_frame(&s, 0x34, SES, 3, -50, 99000000ull);
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);       /* 1 of span 1 */

    /* Reboot (new session): a fresh window, NOT a "late arrival" folded into the old one. The
     * restarted seq lands inside the previous window's span, so only the session distinguishes
     * them — without it LQ would report a bogus ~50% for a perfect fresh link. */
    omi_link_stats_init(&s);
    for (uint32_t q = 0; q < 50; q++) {
        omi_link_stats_on_frame(&s, 0x34, SES, q, -50, q * 20000ull);
    }
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);
    omi_link_stats_on_frame(&s, 0x34, SES2, 0, -50, 2000000ull);   /* rebooted, seq back to 0 */
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);       /* fresh window: 1 of span 1 */
    for (uint32_t q = 1; q < 20; q++) {
        omi_link_stats_on_frame(&s, 0x34, SES2, q, -50, 2000000ull + q * 20000ull);
    }
    CHECK(omi_link_stats_lq(&s, 0x34) == 100);       /* new stream tracked cleanly */

    /* Report: active filter, RSSI last + drained average. */
    omi_link_stats_init(&s);
    omi_link_stats_on_frame(&s, 0x34, SES, 0, -40, 1000000ull);
    omi_link_stats_on_frame(&s, 0x34, SES, 1, -60, 1020000ull);
    omi_link_stats_on_frame(&s, 0x7f, SES, 0, -80, 1500000ull);
    omi_link_report r[OMI_LINK_MAX_TALKERS];
    int n = omi_link_stats_report(&s, 2000000ull, 2000000ull, r, OMI_LINK_MAX_TALKERS);
    CHECK(n == 2);
    CHECK(r[0].originator == 0x34 && r[0].rssi_last == -60 && r[0].rssi_avg == -50);
    CHECK(r[1].originator == 0x7f && r[1].rssi_last == -80);
    /* Second drain with no new frames: only talkers still inside the active window appear. */
    n = omi_link_stats_report(&s, 3000000ull, 2000000ull, r, OMI_LINK_MAX_TALKERS);
    CHECK(n == 2);
    CHECK(r[0].rssi_avg == -60);                     /* drained: falls back to last known level */
    n = omi_link_stats_report(&s, 9000000ull, 2000000ull, r, OMI_LINK_MAX_TALKERS);
    CHECK(n == 0);

    /* Table overflow evicts the longest-silent talker, keeps the rest intact. */
    omi_link_stats_init(&s);
    for (int i = 0; i < OMI_LINK_MAX_TALKERS; i++) {
        omi_link_stats_on_frame(&s, (uint8_t)i, SES, 0, -50, (uint64_t)(i + 1) * 1000ull);
    }
    omi_link_stats_on_frame(&s, 0xEE, SES, 0, -50, 1000000ull);   /* evicts originator 0 (oldest) */
    CHECK(omi_link_stats_lq(&s, 0xEE) == 100);
    CHECK(omi_link_stats_lq(&s, 0) == -1);
    CHECK(omi_link_stats_lq(&s, 1) == 100);

    /* Invalid arguments are errors, not defaults. */
    CHECK(omi_link_stats_on_frame(NULL, 0, SES, 0, 0, 0) == -1);
    CHECK(omi_link_stats_lq(NULL, 0) == -1);
    CHECK(omi_link_stats_report(&s, 0, 0, NULL, 4) == -1);
    CHECK(omi_link_stats_report(&s, 0, 0, r, 0) == -1);

    return TEST_RESULT();
}
