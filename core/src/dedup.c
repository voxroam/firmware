#include "omi/dedup.h"
#include <string.h>

void omi_dedup_init(omi_dedup *d)
{
    memset(d, 0, sizeof(*d));
}

/* Start (originator, session) fresh at `seq`: first sight, or an adopted session switch. */
static void window_reset(omi_dedup *d, uint8_t o, uint16_t session, uint32_t seq)
{
    d->seen[o] = true;
    d->session[o] = session;
    d->highest[o] = seq;
    d->bitmap[o] = 0;
    d->cand_run[o] = 0;
}

bool omi_dedup_accept(omi_dedup *d, uint8_t originator, uint16_t session, uint32_t seq)
{
    if (!d->seen[originator]) {
        window_reset(d, originator, session, seq);
        return true;
    }

    if (session != d->session[originator]) {
        /* A different session = the sender rebooted (its seq restarted), or an old frame is
         * being replayed. Adopt only after OMI_DEDUP_SESSION_SWITCH consecutive frames on the
         * same candidate — see the honest limit in dedup.h. Frames counted toward the switch are
         * NOT accepted (they predate the window they will establish). */
        if (session != d->cand_session[originator]) {
            d->cand_session[originator] = session;
            d->cand_run[originator] = 1;
            return false;
        }
        if (++d->cand_run[originator] < OMI_DEDUP_SESSION_SWITCH) {
            return false;
        }
        window_reset(d, originator, session, seq);
        return true;
    }

    /* A frame on the live session cancels a pending switch: the old sender is still there. */
    d->cand_run[originator] = 0;

    uint32_t hi = d->highest[originator];

    if (seq > hi) {
        /* Advance the window forward by `shift`; record the old highest as seen. */
        uint32_t shift = seq - hi;
        if (shift >= OMI_DEDUP_WINDOW) {
            d->bitmap[originator] = 0;
        } else {
            d->bitmap[originator] = (d->bitmap[originator] << shift)
                                  | (1u << (shift - 1));
        }
        d->highest[originator] = seq;
        return true;
    }

    if (seq == hi) {
        return false;  /* duplicate of highest */
    }

    /* seq < hi : inside the window? */
    uint32_t diff = hi - seq;
    if (diff > OMI_DEDUP_WINDOW) {
        return false;  /* older than the window */
    }
    uint32_t mask = 1u << (diff - 1);
    if (d->bitmap[originator] & mask) {
        return false;  /* already seen */
    }
    d->bitmap[originator] |= mask;
    return true;
}
