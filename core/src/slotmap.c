#include "omi/slotmap.h"
#include <string.h>

void omi_slotmap_init(omi_slotmap *m)
{
    memset(m, 0, sizeof(*m));
}

int omi_slotmap_find(const omi_slotmap *m, uint8_t uid)
{
    if (uid == OMI_SLOT_FREE) {
        return -1;
    }
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        if (m->owner[i] == uid) {
            return i;
        }
    }
    return -1;
}

int omi_slotmap_assign(omi_slotmap *m, uint8_t uid)
{
    if (uid == OMI_SLOT_FREE) {
        return -1;
    }
    if (omi_slotmap_find(m, uid) >= 0) {
        return -2;  /* already seated */
    }
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        if (m->owner[i] == OMI_SLOT_FREE) {
            m->owner[i] = uid;
            m->idle[i] = 0;
            return i;
        }
    }
    return -1;  /* full — surfaced, never silently shared */
}

void omi_slotmap_mark_alive(omi_slotmap *m, uint8_t uid)
{
    int s = omi_slotmap_find(m, uid);
    if (s >= 0) {
        m->idle[s] = 0;
    }
}

int omi_slotmap_age(omi_slotmap *m, uint16_t timeout)
{
    int freed = 0;
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        if (m->owner[i] == OMI_SLOT_FREE) {
            continue;
        }
        m->idle[i]++;
        if (m->idle[i] > timeout) {
            m->owner[i] = OMI_SLOT_FREE;
            m->idle[i] = 0;
            freed++;
        }
    }
    return freed;
}
