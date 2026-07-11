#include "omi/beacon.h"

int omi_beacon_encode(const omi_beacon *b, uint8_t *buf, size_t cap)
{
    if (b == NULL || buf == NULL) {
        return -1;
    }
    if (cap < OMI_BEACON_WIRE_LEN) {
        return -2;
    }

    buf[0] = b->master_id;
    for (int i = 0; i < 4; i++) {
        buf[1 + i] = (uint8_t)((b->epoch >> (8 * i)) & 0xFFu);
    }
    for (int i = 0; i < 8; i++) {
        buf[5 + i] = (uint8_t)((b->master_time_us >> (8 * i)) & 0xFFu);
    }
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        buf[13 + i] = b->slot_owner[i];
    }
    return (int)OMI_BEACON_WIRE_LEN;
}

int omi_beacon_decode(const uint8_t *buf, size_t len, omi_beacon *out)
{
    if (buf == NULL || out == NULL) {
        return -1;
    }
    if (len < OMI_BEACON_WIRE_LEN) {
        return -2;
    }

    out->master_id = buf[0];

    uint32_t epoch = 0;
    for (int i = 0; i < 4; i++) {
        epoch |= (uint32_t)buf[1 + i] << (8 * i);
    }
    out->epoch = epoch;

    uint64_t t = 0;
    for (int i = 0; i < 8; i++) {
        t |= (uint64_t)buf[5 + i] << (8 * i);
    }
    out->master_time_us = t;

    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        out->slot_owner[i] = buf[13 + i];
    }

    return 0;
}
