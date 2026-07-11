#include "omi/timesync.h"

void omi_timesync_init(omi_timesync *ts)
{
    ts->synced = false;
    ts->offset_us = 0;
}

void omi_timesync_on_beacon(omi_timesync *ts, uint64_t master_time_us, uint64_t local_rx_us)
{
    int64_t raw = (int64_t)master_time_us - (int64_t)local_rx_us;

    if (!ts->synced) {
        ts->offset_us = raw;   /* lock on the first beacon */
        ts->synced = true;
        return;
    }

    /* EMA: offset += (raw - offset) / ALPHA_DEN. */
    ts->offset_us += (raw - ts->offset_us) / OMI_TIMESYNC_ALPHA_DEN;
}

uint64_t omi_timesync_now(const omi_timesync *ts, uint64_t local_now_us)
{
    return (uint64_t)((int64_t)local_now_us + ts->offset_us);
}

bool omi_timesync_is_synced(const omi_timesync *ts)
{
    return ts->synced;
}
