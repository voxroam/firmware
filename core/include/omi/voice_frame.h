/*
 * Voice frame wire format (the corrected mesh_voice_packet).
 *
 * Fixes vs. the original draft (see firmware/README.md → Corrected voice frame):
 *   - payload is ~20 ms of Opus (~40-80 B), NOT 240 B / ~120 ms which blows the latency budget
 *   - carries a `ttl` hop-limit field, absent in the draft, or relayed packets loop forever
 *
 * Serialized explicitly (little-endian) rather than by struct memory layout, so the wire
 * format does not depend on compiler packing or host/device endianness.
 */
#ifndef OMI_VOICE_FRAME_H
#define OMI_VOICE_FRAME_H

#include <stdint.h>
#include <stddef.h>

#define OMI_VOICE_HDR_LEN     9u   /* originator(1) + seq(4) + session(2) + ttl(1) + payload_len(1) */
#define OMI_VOICE_MAX_PAYLOAD 80u  /* ~20 ms Opus @ 16 kbps; fits ESP-NOW 250 B with headroom */
#define OMI_VOICE_MAX_WIRE    (OMI_VOICE_HDR_LEN + OMI_VOICE_MAX_PAYLOAD)

typedef struct {
    uint8_t  originator_id;   /* transmitting node */
    uint32_t sequence_num;    /* per-originator per-session, for dedup + AEAD nonce */
    uint16_t session;         /* random per boot — reconnection after a reboot (the receiver's
                               * dedup would otherwise mute a restarted sender until its fresh
                               * seq re-passed the old high-water mark) AND AEAD nonce uniqueness
                               * across boots (same key + restarted seq = nonce reuse without it) */
    uint8_t  ttl;             /* hop limit — decrement per relay, drop at 0 */
    uint8_t  payload_len;     /* Opus bytes in payload[] */
    uint8_t  payload[OMI_VOICE_MAX_PAYLOAD];
} omi_voice_frame;

/* Serialize to a wire buffer. Returns bytes written (>0), or:
 *   -1 null argument, -2 payload_len over max, -3 buffer too small.
 * Never truncates silently. */
int omi_voice_frame_encode(const omi_voice_frame *f, uint8_t *buf, size_t cap);

/* Parse a wire buffer. Returns 0 on success, or:
 *   -1 null argument, -2 shorter than header, -3 payload_len over max,
 *   -4 buffer shorter than header+payload_len.
 * Does not guess or default malformed fields. */
int omi_voice_frame_decode(const uint8_t *buf, size_t len, omi_voice_frame *out);

#endif /* OMI_VOICE_FRAME_H */
