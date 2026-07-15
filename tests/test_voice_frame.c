#include "omi/voice_frame.h"
#include "check.h"
#include <string.h>

static void test_roundtrip(void)
{
    omi_voice_frame in;
    memset(&in, 0, sizeof(in));
    in.originator_id = 3;
    in.sequence_num  = 0x01020304u;   /* exercises all four LE bytes */
    in.session       = 0xBEEF;        /* exercises both session LE bytes */
    in.ttl           = 2;
    in.payload_len   = 40;
    for (int i = 0; i < 40; i++) {
        in.payload[i] = (uint8_t)(i * 7 + 1);
    }

    uint8_t wire[OMI_VOICE_MAX_WIRE];
    int n = omi_voice_frame_encode(&in, wire, sizeof(wire));
    CHECK(n == (int)OMI_VOICE_HDR_LEN + 40);

    /* little-endian sequence + session on the wire */
    CHECK(wire[1] == 0x04 && wire[2] == 0x03 && wire[3] == 0x02 && wire[4] == 0x01);
    CHECK(wire[5] == 0xEF && wire[6] == 0xBE);

    omi_voice_frame out;
    memset(&out, 0, sizeof(out));
    int r = omi_voice_frame_decode(wire, (size_t)n, &out);
    CHECK(r == 0);
    CHECK(out.originator_id == in.originator_id);
    CHECK(out.sequence_num == in.sequence_num);
    CHECK(out.session == in.session);
    CHECK(out.ttl == in.ttl);
    CHECK(out.payload_len == in.payload_len);
    CHECK(memcmp(out.payload, in.payload, in.payload_len) == 0);
}

static void test_encode_errors(void)
{
    omi_voice_frame f;
    memset(&f, 0, sizeof(f));
    f.payload_len = 10;
    uint8_t small[5];

    CHECK(omi_voice_frame_encode(NULL, small, sizeof(small)) == -1);
    CHECK(omi_voice_frame_encode(&f, NULL, sizeof(small)) == -1);
    CHECK(omi_voice_frame_encode(&f, small, sizeof(small)) == -3);  /* buffer too small */

    f.payload_len = OMI_VOICE_MAX_PAYLOAD + 1;
    uint8_t big[OMI_VOICE_MAX_WIRE];
    CHECK(omi_voice_frame_encode(&f, big, sizeof(big)) == -2);      /* payload over max */
}

static void test_decode_errors(void)
{
    uint8_t buf[OMI_VOICE_MAX_WIRE];
    memset(buf, 0, sizeof(buf));
    omi_voice_frame out;

    CHECK(omi_voice_frame_decode(buf, 3, &out) == -2);   /* shorter than header */

    buf[8] = OMI_VOICE_MAX_PAYLOAD + 1;                  /* claims oversized payload */
    CHECK(omi_voice_frame_decode(buf, OMI_VOICE_HDR_LEN, &out) == -3);

    buf[8] = 40;                                         /* claims 40 but buffer too short */
    CHECK(omi_voice_frame_decode(buf, OMI_VOICE_HDR_LEN + 10, &out) == -4);
}

int main(void)
{
    test_roundtrip();
    test_encode_errors();
    test_decode_errors();
    return TEST_RESULT();
}
