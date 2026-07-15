#include "omi/voice_frame.h"
#include <string.h>

int omi_voice_frame_encode(const omi_voice_frame *f, uint8_t *buf, size_t cap)
{
    if (f == NULL || buf == NULL) {
        return -1;
    }
    if (f->payload_len > OMI_VOICE_MAX_PAYLOAD) {
        return -2;
    }
    size_t need = (size_t)OMI_VOICE_HDR_LEN + f->payload_len;
    if (cap < need) {
        return -3;
    }

    buf[0] = f->originator_id;
    buf[1] = (uint8_t)(f->sequence_num & 0xFFu);
    buf[2] = (uint8_t)((f->sequence_num >> 8) & 0xFFu);
    buf[3] = (uint8_t)((f->sequence_num >> 16) & 0xFFu);
    buf[4] = (uint8_t)((f->sequence_num >> 24) & 0xFFu);
    buf[5] = (uint8_t)(f->session & 0xFFu);
    buf[6] = (uint8_t)((f->session >> 8) & 0xFFu);
    buf[7] = f->ttl;
    buf[8] = f->payload_len;
    memcpy(buf + OMI_VOICE_HDR_LEN, f->payload, f->payload_len);

    return (int)need;
}

int omi_voice_frame_decode(const uint8_t *buf, size_t len, omi_voice_frame *out)
{
    if (buf == NULL || out == NULL) {
        return -1;
    }
    if (len < OMI_VOICE_HDR_LEN) {
        return -2;
    }

    uint8_t payload_len = buf[8];
    if (payload_len > OMI_VOICE_MAX_PAYLOAD) {
        return -3;
    }
    if (len < (size_t)OMI_VOICE_HDR_LEN + payload_len) {
        return -4;
    }

    out->originator_id = buf[0];
    out->sequence_num = (uint32_t)buf[1]
                      | ((uint32_t)buf[2] << 8)
                      | ((uint32_t)buf[3] << 16)
                      | ((uint32_t)buf[4] << 24);
    out->session = (uint16_t)((uint16_t)buf[5] | ((uint16_t)buf[6] << 8));
    out->ttl = buf[7];
    out->payload_len = payload_len;
    memcpy(out->payload, buf + OMI_VOICE_HDR_LEN, payload_len);

    return 0;
}
