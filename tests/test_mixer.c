#include "omi/mixer.h"
#include "omi/opus_codec.h"
#include "check.h"

#include <math.h>
#include <string.h>

#define SES 0x0777u   /* a sender session (one boot) */

/* One real Opus packet (a tone), so tick() exercises actual decode, not a stub. */
static uint8_t g_pkt[OMI_VOICE_MAX_PAYLOAD];
static int     g_pkt_len;

static void make_packet(void)
{
    omi_opus_encoder *e = omi_opus_encoder_create();
    int16_t pcm[OMI_FRAME_SAMPLES];
    for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * 3.14159265 * 440.0 * i / OMI_SAMPLE_RATE_HZ));
    }
    g_pkt_len = omi_opus_encode(e, pcm, g_pkt, sizeof(g_pkt));
    omi_opus_encoder_destroy(e);
}

static void prime(omi_mixer *m, uint8_t uid, uint16_t session, uint32_t base)
{
    for (uint32_t s = 0; s < OMI_MIXER_START_DEPTH; s++) {
        CHECK(omi_mixer_push(m, uid, session, base + s, g_pkt, (uint8_t)g_pkt_len) == true);
    }
}

static void test_two_talkers_mix(void)
{
    omi_mixer *m = omi_mixer_create();
    CHECK(m != NULL);

    prime(m, 0x11, SES, 100);
    prime(m, 0x22, SES, 100);
    CHECK(omi_mixer_active(m) == 2);

    int16_t out[OMI_FRAME_SAMPLES];
    unsigned dec = 0, con = 0;
    int contrib = omi_mixer_tick(m, out, &dec, &con);
    CHECK(contrib == 2);   /* both talkers decoded into the mix */
    CHECK(dec == 2);
    CHECK(con == 0);

    omi_mixer_destroy(m);
}

static void test_table_full(void)
{
    omi_mixer *m = omi_mixer_create();
    /* Claim all 8 slots, then a 9th distinct originator must be rejected (not merged). */
    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        CHECK(omi_mixer_push(m, (uint8_t)(0x30 + i), SES, 1, g_pkt, (uint8_t)g_pkt_len) == true);
    }
    CHECK(omi_mixer_active(m) == OMI_MIXER_MAX_TALKERS);
    CHECK(omi_mixer_push(m, 0xF0, SES, 1, g_pkt, (uint8_t)g_pkt_len) == false);  /* full → reported */
    omi_mixer_destroy(m);
}

static void test_loss_conceals(void)
{
    omi_mixer *m = omi_mixer_create();
    /* seq 100,101,103 (102 lost) — after priming, a pop hits the gap and conceals. */
    CHECK(omi_mixer_push(m, 0x44, SES, 100, g_pkt, (uint8_t)g_pkt_len) == true);
    CHECK(omi_mixer_push(m, 0x44, SES, 101, g_pkt, (uint8_t)g_pkt_len) == true);
    CHECK(omi_mixer_push(m, 0x44, SES, 103, g_pkt, (uint8_t)g_pkt_len) == true);  /* primes (3 pushes) */

    int16_t out[OMI_FRAME_SAMPLES];
    unsigned dec = 0, con = 0;
    omi_mixer_tick(m, out, &dec, &con);  /* 100 */
    omi_mixer_tick(m, out, &dec, &con);  /* 101 */
    omi_mixer_tick(m, out, &dec, &con);  /* gap at 102 → conceal */
    CHECK(con == 1);
    omi_mixer_destroy(m);
}

static void test_idle_reclaim(void)
{
    omi_mixer *m = omi_mixer_create();
    prime(m, 0x55, SES, 100);
    CHECK(omi_mixer_active(m) == 1);

    int16_t out[OMI_FRAME_SAMPLES];
    /* drain the 3 primed frames, then run past the idle timeout with no new pushes */
    for (int i = 0; i < OMI_MIXER_START_DEPTH + OMI_MIXER_IDLE_RECLAIM + 2; i++) {
        omi_mixer_tick(m, out, NULL, NULL);
    }
    CHECK(omi_mixer_active(m) == 0);   /* silent talker reclaimed */
    omi_mixer_destroy(m);
}

/* A talker reboots: same uid, NEW session, seq back to 0. The jitter buffer has locked its
 * playout position to the old run, so without re-priming on the session change every restarted
 * frame is rejected as already-played — the talker would go permanently silent. */
static void test_reboot_reprimes_talker(void)
{
    omi_mixer *m = omi_mixer_create();
    prime(m, 0x66, 0x1111, 5000);              /* a long-running stream */
    int16_t out[OMI_FRAME_SAMPLES];
    omi_mixer_tick(m, out, NULL, NULL);
    CHECK(omi_mixer_active(m) == 1);

    /* Reboot: seq 0..2 on a new session must be accepted, not rejected as stale. */
    for (uint32_t s = 0; s < OMI_MIXER_START_DEPTH; s++) {
        CHECK(omi_mixer_push(m, 0x66, 0x2222, s, g_pkt, (uint8_t)g_pkt_len) == true);
    }
    CHECK(omi_mixer_active(m) == 1);           /* re-primed in place, not a second slot */

    unsigned dec = 0, con = 0;
    CHECK(omi_mixer_tick(m, out, &dec, &con) == 1);   /* the restarted stream plays */
    CHECK(dec == 1);
    CHECK(con == 0);
    omi_mixer_destroy(m);
}

int main(void)
{
    make_packet();
    CHECK(g_pkt_len > 0);
    test_two_talkers_mix();
    test_table_full();
    test_loss_conceals();
    test_idle_reclaim();
    test_reboot_reprimes_talker();
    return TEST_RESULT();
}
