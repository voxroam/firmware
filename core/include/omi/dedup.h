/*
 * Sequence-number dedup / anti-replay, per (originator, session).
 *
 * ESP-NOW broadcasts have no dedup and, with hop-limited relay, the same frame arrives
 * multiple times. Each originator's frames carry a monotonic sequence number; this rejects
 * duplicates and frames older than a sliding window.
 *
 * The same window doubles as replay protection once frames are authenticated (a replayed
 * AEAD nonce is a stale sequence number — see firmware/security.md).
 *
 * SESSIONS. A sender's seq restarts at 0 every boot, which the window alone reads as a flood
 * of stale frames: before sessions existed, a rebooted node stayed MUTED at every receiver
 * until its fresh seq climbed past the pre-reboot high-water mark (~minutes at 50 fps, or
 * never). Each sender therefore stamps a random per-boot `session` (omi/voice_frame.h) and a
 * changed session means "new stream, reset the window".
 *
 * A session switch is gated by OMI_DEDUP_SESSION_SWITCH consecutive frames carrying the same
 * new session, so one stray/replayed old frame cannot reset a live window. HONEST LIMIT: this
 * raises the cost of a cross-session replay, it does not close it — an attacker who can replay
 * a captured burst can still force a window reset and re-play that session's frames. Closing it
 * needs a monotonic counter in NVS or a join handshake; neither is built (see security.md).
 *
 * Rejections are the caller's signal to count, not to silently drop-and-forget.
 */
#ifndef OMI_DEDUP_H
#define OMI_DEDUP_H

#include <stdint.h>
#include <stdbool.h>

#define OMI_DEDUP_ORIGINATORS   256  /* indexed directly by originator_id */
#define OMI_DEDUP_WINDOW        32   /* frames below `highest` tracked for replay */
#define OMI_DEDUP_SESSION_SWITCH 3   /* consecutive frames on a new session before adopting it
                                      * (~60 ms at 50 fps: reconnect is imperceptible, a lone
                                      * replayed frame is not enough to reset the window) */

typedef struct {
    uint32_t highest[OMI_DEDUP_ORIGINATORS];
    uint32_t bitmap[OMI_DEDUP_ORIGINATORS];  /* bit i set => (highest-1-i) already seen */
    bool     seen[OMI_DEDUP_ORIGINATORS];
    uint16_t session[OMI_DEDUP_ORIGINATORS];      /* the accepted (live) session per originator */
    uint16_t cand_session[OMI_DEDUP_ORIGINATORS]; /* session being counted toward a switch */
    uint8_t  cand_run[OMI_DEDUP_ORIGINATORS];     /* consecutive frames seen on cand_session */
} omi_dedup;

void omi_dedup_init(omi_dedup *d);

/* Returns true if (originator, session, seq) is NEW → accept; false if duplicate, too old, or
 * a not-yet-adopted session. Updates state only on accept (and on switch bookkeeping). */
bool omi_dedup_accept(omi_dedup *d, uint8_t originator, uint16_t session, uint32_t seq);

#endif /* OMI_DEDUP_H */
