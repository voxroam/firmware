#include "omi/link_stats.h"
#include <string.h>

static inline uint32_t slot_of(uint32_t seq) { return seq % OMI_LINK_WINDOW; }

static inline bool bit_get(const uint8_t *bm, uint32_t i) { return (bm[i / 8] >> (i % 8)) & 1u; }
static inline void bit_set(uint8_t *bm, uint32_t i)       { bm[i / 8] |= (uint8_t)(1u << (i % 8)); }
static inline void bit_clr(uint8_t *bm, uint32_t i)       { bm[i / 8] &= (uint8_t)~(1u << (i % 8)); }

void omi_link_stats_init(omi_link_stats *s)
{
    memset(s, 0, sizeof(*s));
}

/* Start a talker's window fresh at `seq` (first sight, or a new session = sender reboot). */
static void talker_reset(omi_link_talker *t, uint8_t originator, uint16_t session, uint32_t seq)
{
    memset(t, 0, sizeof(*t));
    t->in_use = true;
    t->originator = originator;
    t->session = session;
    t->head_seq = seq;
    t->span = 1;
    t->received = 1;
    bit_set(t->bitmap, slot_of(seq));
}

static omi_link_talker *find_or_claim(omi_link_stats *s, uint8_t originator)
{
    omi_link_talker *free_slot = NULL;
    omi_link_talker *oldest = NULL;
    for (int i = 0; i < OMI_LINK_MAX_TALKERS; i++) {
        omi_link_talker *t = &s->t[i];
        if (t->in_use && t->originator == originator) {
            return t;
        }
        if (!t->in_use) {
            if (free_slot == NULL) free_slot = t;
        } else if (oldest == NULL || t->last_rx_us < oldest->last_rx_us) {
            oldest = t;
        }
    }
    if (free_slot != NULL) {
        return free_slot;
    }
    /* Table full: evict the longest-silent talker. Bounded memory; newest links win. */
    return oldest;
}

int omi_link_stats_on_frame(omi_link_stats *s, uint8_t originator, uint16_t session,
                            uint32_t seq, int rssi_dbm, uint64_t now_us)
{
    if (s == NULL) {
        return -1;
    }
    omi_link_talker *t = find_or_claim(s, originator);

    if (!t->in_use || t->originator != originator) {
        talker_reset(t, originator, session, seq);        /* first sight (or evicted slot) */
    } else if (t->session != session) {
        talker_reset(t, originator, session, seq);        /* sender rebooted → fresh link */
    } else if (seq > t->head_seq) {
        uint32_t delta = seq - t->head_seq;
        if (delta >= OMI_LINK_WINDOW) {
            /* Gap swallowed the whole window: everything before `seq` in it was missed. */
            memset(t->bitmap, 0, sizeof(t->bitmap));
            t->received = 0;
            t->span = OMI_LINK_WINDOW;
        } else {
            /* Advance one seq at a time; each new head slot evicts the seq that was
             * OMI_LINK_WINDOW behind it. */
            for (uint32_t k = 1; k <= delta; k++) {
                uint32_t sl = slot_of(t->head_seq + k);
                if (bit_get(t->bitmap, sl)) {
                    bit_clr(t->bitmap, sl);
                    t->received--;
                }
            }
            t->span += delta;
            if (t->span > OMI_LINK_WINDOW) t->span = OMI_LINK_WINDOW;
        }
        t->head_seq = seq;
        bit_set(t->bitmap, slot_of(seq));
        t->received++;
    } else if (t->head_seq - seq < OMI_LINK_WINDOW) {
        /* Late arrival inside the window (dedup already filtered duplicates). */
        uint32_t sl = slot_of(seq);
        if (!bit_get(t->bitmap, sl)) {
            bit_set(t->bitmap, sl);
            t->received++;
        }
    } else {
        /* Far below the window on the SAME session — not a reboot (that changes the session).
         * A very late straggler; dedup would have dropped it. Start a fresh window rather than
         * fold an unexplained seq into the current one. */
        talker_reset(t, originator, session, seq);
    }

    t->last_rx_us = now_us;
    t->rssi_last = rssi_dbm;
    t->rssi_sum += rssi_dbm;
    t->rssi_n++;
    return 0;
}

int omi_link_stats_lq(const omi_link_stats *s, uint8_t originator)
{
    if (s == NULL) {
        return -1;
    }
    for (int i = 0; i < OMI_LINK_MAX_TALKERS; i++) {
        const omi_link_talker *t = &s->t[i];
        if (t->in_use && t->originator == originator) {
            return (int)((t->received * 100u) / t->span);
        }
    }
    return -1;
}

int omi_link_stats_report(omi_link_stats *s, uint64_t now_us, uint64_t active_window_us,
                          omi_link_report *out, int out_max)
{
    if (s == NULL || out == NULL || out_max <= 0) {
        return -1;
    }
    int n = 0;
    for (int i = 0; i < OMI_LINK_MAX_TALKERS && n < out_max; i++) {
        omi_link_talker *t = &s->t[i];
        if (!t->in_use || now_us - t->last_rx_us > active_window_us) {
            continue;
        }
        out[n].originator = t->originator;
        out[n].lq_pct     = (int)((t->received * 100u) / t->span);
        out[n].rssi_last  = t->rssi_last;
        /* rssi_n is 0 only if nothing arrived since the last drain — such a talker is either
         * outside active_window_us (filtered above) or the report cadence outruns the frame
         * cadence; report the last known level rather than a fabricated average of nothing. */
        out[n].rssi_avg   = t->rssi_n ? (int)(t->rssi_sum / (int32_t)t->rssi_n) : t->rssi_last;
        out[n].last_rx_us = t->last_rx_us;
        t->rssi_sum = 0;
        t->rssi_n = 0;
        n++;
    }
    return n;
}
