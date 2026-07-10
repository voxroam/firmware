/*
 * Sequence-number dedup / anti-replay.
 *
 * ESP-NOW broadcasts have no dedup and, with hop-limited relay, the same frame arrives
 * multiple times. Each originator's frames carry a monotonic sequence number; this rejects
 * duplicates and frames older than a sliding window.
 *
 * The same window doubles as replay protection once frames are authenticated (a replayed
 * AEAD nonce is a stale sequence number — see firmware/security.md).
 *
 * Rejections are the caller's signal to count, not to silently drop-and-forget.
 */
#ifndef OMI_DEDUP_H
#define OMI_DEDUP_H

#include <stdint.h>
#include <stdbool.h>

#define OMI_DEDUP_ORIGINATORS 256  /* indexed directly by originator_id */
#define OMI_DEDUP_WINDOW      32   /* frames below `highest` tracked for replay */

typedef struct {
    uint32_t highest[OMI_DEDUP_ORIGINATORS];
    uint32_t bitmap[OMI_DEDUP_ORIGINATORS];  /* bit i set => (highest-1-i) already seen */
    bool     seen[OMI_DEDUP_ORIGINATORS];
} omi_dedup;

void omi_dedup_init(omi_dedup *d);

/* Returns true if (originator, seq) is NEW → accept; false if duplicate or too old.
 * Updates state only on accept. */
bool omi_dedup_accept(omi_dedup *d, uint8_t originator, uint32_t seq);

#endif /* OMI_DEDUP_H */
