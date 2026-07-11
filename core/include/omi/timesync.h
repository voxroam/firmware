/*
 * Clock discipline — align a node's local clock to the beacon master's.
 *
 * TDMA slots require every node to agree on when a frame boundary is. Each node keeps an
 * offset estimate (disciplined_time = local_time + offset) updated from beacons, smoothed
 * with an EMA to reject the reception-time jitter that ESP-NOW inherits from 802.11 (the
 * "soft TDMA" problem — beacons don't arrive at a deterministic instant).
 *
 * First cut: offset tracking only. Frequency/skew correction (a PI loop) is a later
 * refinement; with a short beacon interval, offset-EMA already bounds the error.
 *
 * A node reports its sync state honestly (omi_timesync_is_synced) — an unsynced node signals
 * it, it does not pretend to be aligned (no-silent-default rule).
 */
#ifndef OMI_TIMESYNC_H
#define OMI_TIMESYNC_H

#include <stdint.h>
#include <stdbool.h>

/* EMA weight = 1 / OMI_TIMESYNC_ALPHA_DEN applied to each new measurement. */
#define OMI_TIMESYNC_ALPHA_DEN 4

typedef struct {
    bool    synced;
    int64_t offset_us;  /* disciplined_time = local_time + offset_us */
} omi_timesync;

void omi_timesync_init(omi_timesync *ts);

/* Update from a received beacon: master_time_us is the beacon's timestamp, local_rx_us is
 * this node's local clock at reception. First beacon locks the offset; later ones EMA it. */
void omi_timesync_on_beacon(omi_timesync *ts, uint64_t master_time_us, uint64_t local_rx_us);

/* Disciplined estimate of shared (master) time given the current local clock. */
uint64_t omi_timesync_now(const omi_timesync *ts, uint64_t local_now_us);

bool omi_timesync_is_synced(const omi_timesync *ts);

#endif /* OMI_TIMESYNC_H */
