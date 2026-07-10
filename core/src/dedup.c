#include "omi/dedup.h"
#include <string.h>

void omi_dedup_init(omi_dedup *d)
{
    memset(d, 0, sizeof(*d));
}

bool omi_dedup_accept(omi_dedup *d, uint8_t originator, uint32_t seq)
{
    if (!d->seen[originator]) {
        d->seen[originator] = true;
        d->highest[originator] = seq;
        d->bitmap[originator] = 0;
        return true;
    }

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
