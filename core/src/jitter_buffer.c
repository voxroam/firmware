#include "omi/jitter_buffer.h"
#include <string.h>

void omi_jitter_init(omi_jitter_buffer *jb)
{
    memset(jb, 0, sizeof(*jb));
}

bool omi_jitter_push(omi_jitter_buffer *jb, uint32_t seq, const uint8_t *payload, uint8_t len)
{
    if (len > OMI_VOICE_MAX_PAYLOAD) {
        return false;
    }
    if (len > 0 && payload == NULL) {
        return false;
    }

    if (!jb->locked) {
        jb->locked = true;
        jb->next_seq = seq;
    }

    if (seq < jb->next_seq) {
        return false;  /* already played out */
    }
    if (seq >= jb->next_seq + OMI_JB_CAPACITY) {
        return false;  /* beyond the window */
    }

    uint32_t idx = seq % OMI_JB_CAPACITY;
    jb->slot[idx].present = true;
    jb->slot[idx].len = len;
    if (len > 0) {
        memcpy(jb->slot[idx].data, payload, len);
    }
    return true;
}

omi_jb_status omi_jitter_pop(omi_jitter_buffer *jb, uint8_t *out, uint8_t *out_len)
{
    if (!jb->locked) {
        return OMI_JB_UNDERRUN;
    }

    uint32_t idx = jb->next_seq % OMI_JB_CAPACITY;
    if (jb->slot[idx].present) {
        uint8_t len = jb->slot[idx].len;
        if (out != NULL && out_len != NULL) {
            memcpy(out, jb->slot[idx].data, len);
            *out_len = len;
        }
        jb->slot[idx].present = false;
        jb->next_seq++;
        return OMI_JB_OK;
    }

    /* Playout slot empty. If a later frame is buffered, the missing one is lost → conceal.
     * If nothing is ahead, we are simply waiting → underrun (do not advance). */
    for (uint32_t s = jb->next_seq + 1; s < jb->next_seq + OMI_JB_CAPACITY; s++) {
        if (jb->slot[s % OMI_JB_CAPACITY].present) {
            jb->next_seq++;  /* skip the lost frame */
            return OMI_JB_LOSS;
        }
    }
    return OMI_JB_UNDERRUN;
}
