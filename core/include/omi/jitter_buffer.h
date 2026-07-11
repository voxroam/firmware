/*
 * Playout jitter buffer.
 *
 * Absorbs reordering and exposes losses as an explicit status so the decoder can conceal
 * them — a lost frame is concealed AND signalled (OMI_JB_LOSS), never silently skipped.
 *
 * Offline/host use: push all received frames, then pop until OMI_JB_UNDERRUN to drain.
 * Device use later: pop on a playout timer at a target depth. Same state machine.
 */
#ifndef OMI_JITTER_BUFFER_H
#define OMI_JITTER_BUFFER_H

#include "omi/voice_frame.h"
#include <stdint.h>
#include <stdbool.h>

#define OMI_JB_CAPACITY 64  /* frames tracked ahead of the playout position */

typedef enum {
    OMI_JB_OK = 0,    /* frame present → copied to out; position advanced */
    OMI_JB_LOSS,      /* gap at playout position → conceal; position advanced */
    OMI_JB_UNDERRUN   /* nothing playable → position NOT advanced (wait) */
} omi_jb_status;

typedef struct {
    bool     locked;     /* next_seq set from the first pushed frame */
    uint32_t next_seq;
    struct {
        bool    present;
        uint8_t len;
        uint8_t data[OMI_VOICE_MAX_PAYLOAD];
    } slot[OMI_JB_CAPACITY];
} omi_jitter_buffer;

void omi_jitter_init(omi_jitter_buffer *jb);

/* Buffer a received frame. Returns true if stored, false if rejected
 * (already played, beyond capacity, or invalid args). */
bool omi_jitter_push(omi_jitter_buffer *jb, uint32_t seq, const uint8_t *payload, uint8_t len);

/* Advance playout by one frame. On OMI_JB_OK, copies payload into out (out_len set). */
omi_jb_status omi_jitter_pop(omi_jitter_buffer *jb, uint8_t *out, uint8_t *out_len);

#endif /* OMI_JITTER_BUFFER_H */
