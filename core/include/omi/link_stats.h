/*
 * Per-talker link quality (LQ) + RSSI — bench/debug instrumentation, ELRS-style.
 *
 * LQ is the fraction of expected voice frames actually received from an originator over a
 * sliding window of OMI_LINK_WINDOW consecutive sequence numbers (100 frames = 2 s at the
 * 50 fps voice cadence — the same window ExpressLRS uses for its LQ figure). "Expected" comes
 * from the monotonic per-originator sequence numbers already carried by every voice frame, so
 * this needs no extra wire bytes and no protocol change.
 *
 * RSSI is radio-specific and enters through the caller (the ESP-NOW port reports per-datagram
 * dBm; the host sim has no RSSI and its tests pass synthetic values). The core only aggregates.
 *
 * Feed it AFTER dedup accepts a frame: dedup guarantees each (originator, session, seq) arrives
 * here at most once, so a set bit is counted exactly once. A sender reboot (new `session`, seq
 * restarted) resets that talker's window — the new stream is reported as a fresh link rather
 * than averaged into the old one's state, and its restarted seq is never mistaken for a late
 * arrival in the previous session's window.
 */
#ifndef OMI_LINK_STATS_H
#define OMI_LINK_STATS_H

#include <stdint.h>
#include <stdbool.h>

#define OMI_LINK_WINDOW      100  /* frames; 2 s at 50 fps */
#define OMI_LINK_MAX_TALKERS 8    /* matches the 2-8 node design ceiling */

typedef struct {
    bool     in_use;
    uint8_t  originator;
    uint16_t session;    /* sender's per-boot id; a change starts a fresh window */
    uint32_t head_seq;   /* newest sequence number incorporated into the window */
    uint32_t span;       /* valid window slots so far (grows to OMI_LINK_WINDOW) */
    uint32_t received;   /* set bits inside the window */
    uint8_t  bitmap[(OMI_LINK_WINDOW + 7) / 8];   /* ring keyed by seq % OMI_LINK_WINDOW */
    uint64_t last_rx_us;
    int      rssi_last;
    int32_t  rssi_sum;   /* accumulates between report() drains */
    uint32_t rssi_n;
} omi_link_talker;

typedef struct {
    omi_link_talker t[OMI_LINK_MAX_TALKERS];
} omi_link_stats;

typedef struct {
    uint8_t  originator;
    int      lq_pct;     /* 0-100: received / expected over the window */
    int      rssi_last;  /* dBm of the newest frame */
    int      rssi_avg;   /* mean dBm since the previous report() drain */
    uint64_t last_rx_us;
} omi_link_report;

void omi_link_stats_init(omi_link_stats *s);

/* Record one dedup-accepted voice frame. rssi_dbm is the receive strength the radio reported
 * for that datagram; now_us is the arrival timestamp. A `session` different from the tracked
 * one starts a fresh window for that originator. If the talker table is full, the entry with
 * the oldest last_rx_us is evicted for the newcomer (bounded memory, newest links win).
 * Returns 0, or -1 on invalid arguments. */
int omi_link_stats_on_frame(omi_link_stats *s, uint8_t originator, uint16_t session,
                            uint32_t seq, int rssi_dbm, uint64_t now_us);

/* Current LQ (0-100) for one originator, or -1 if that originator is not tracked. */
int omi_link_stats_lq(const omi_link_stats *s, uint8_t originator);

/* Fill `out` with every talker heard within the last active_window_us and drain their RSSI
 * averages. Returns the number of entries written (0 when no link is active), or -1 on
 * invalid arguments. */
int omi_link_stats_report(omi_link_stats *s, uint64_t now_us, uint64_t active_window_us,
                          omi_link_report *out, int out_max);

#endif /* OMI_LINK_STATS_H */
