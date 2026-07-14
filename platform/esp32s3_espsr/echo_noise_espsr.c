/*
 * Echo/noise port — esp-sr acoustic echo canceller (esp_aec.h), real implementation.
 *
 * The core calls process(mic, speaker_ref, 320) once per 20 ms voice frame and expects the
 * echo-cancelled mic back in place. esp-sr's AEC works in 256-sample (16 ms) chunks, so this
 * rate-matches 320-in <-> 256-processed <-> 320-out through small ring buffers. Steady-state
 * latency is ~one frame; the first frame primes (emits silence) until enough cancelled output
 * exists — an inherent rate-match delay, not a silent default.
 *
 * The reference is the frame this node last played to its speaker (wired in audio_task). With no
 * speaker yet, ref is silence -> nothing to cancel -> mic passes through, and this validates the
 * plumbing. When the amp+speaker are wired, echo cancellation is live with no code change.
 *
 * NOTE: this is the BARE AEC (echo only). Noise suppression is the full-AFE feed/fetch pipeline
 * (see firmware/docs/aec.md) — a separate, asynchronous stage not yet in the real-time path.
 *
 * On AEC init failure process() passes the mic through, and omi_esp32s3_echo_noise_espsr_ok()
 * returns false. The caller MUST act on that. A serial ESP_LOGE is NOT "surfacing" it: nobody is
 * attached to a UART inside a helmet at 100 km/h, and un-cancelled full-duplex in a shared
 * speaker/mic shell is feedback in the rider's ears — worse than not transmitting at all. This
 * file reports; app_main decides (it disables voice TX, mirroring the group-key failure path).
 */
#include "omi_port_esp32s3.h"

#include <string.h>
#include "esp_aec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "omi/opus_codec.h"   /* OMI_FRAME_SAMPLES */

static const char *TAG = "aec";

#define AEC_RING_CAP 1024   /* > frame(320) + chunk(256) with headroom */

typedef struct {
    aec_handle_t *aec;
    int      chunk;                 /* esp-sr AEC frame size (256) */
    int16_t *in_mic, *in_ref;       /* 16-aligned input rings */
    int16_t *out_buf;               /* 16-aligned cancelled-output ring */
    int      in_count, out_count;
} aec_state;

static aec_state s;

static int16_t *aligned(int samples)
{
    return heap_caps_aligned_alloc(16, (size_t)samples * sizeof(int16_t), MALLOC_CAP_DEFAULT);
}

static void process(void *ctx, int16_t *mic, const int16_t *speaker_ref, int frame_samples)
{
    aec_state *c = ctx;
    if (c->aec == NULL) {
        return;   /* init failed (already logged) — passthrough, echo uncancelled */
    }

    /* append this frame's mic + reference to the input rings */
    memcpy(&c->in_mic[c->in_count], mic, (size_t)frame_samples * sizeof(int16_t));
    memcpy(&c->in_ref[c->in_count], speaker_ref, (size_t)frame_samples * sizeof(int16_t));
    c->in_count += frame_samples;

    /* cancel whole 256-sample chunks; 320 & 256 are both multiples of 8, so every offset the AEC
     * touches stays 16-aligned */
    while (c->in_count >= c->chunk) {
        aec_process(c->aec, c->in_mic, c->in_ref, &c->out_buf[c->out_count]);
        c->out_count += c->chunk;
        c->in_count  -= c->chunk;
        memmove(c->in_mic, &c->in_mic[c->chunk], (size_t)c->in_count * sizeof(int16_t));
        memmove(c->in_ref, &c->in_ref[c->chunk], (size_t)c->in_count * sizeof(int16_t));
    }

    /* emit one cancelled frame in place, or silence while priming */
    if (c->out_count >= frame_samples) {
        memcpy(mic, c->out_buf, (size_t)frame_samples * sizeof(int16_t));
        c->out_count -= frame_samples;
        memmove(c->out_buf, &c->out_buf[frame_samples], (size_t)c->out_count * sizeof(int16_t));
    } else {
        memset(mic, 0, (size_t)frame_samples * sizeof(int16_t));   /* rate-match priming (~1 frame) */
    }
}

omi_echo_noise_port omi_esp32s3_echo_noise_espsr(void)
{
    /* Force the adaptive-filter state into INTERNAL RAM. The simple aec_create() lands it in
     * PSRAM, and the per-sample filter MACs thrash it — ~10 ms/frame, which drops the audio loop
     * below 50 fps and starves the idle WDT. Internal RAM makes it ~4x faster. */
    aec_config_t cfg = {
        .mic_num = 1, .ref_num = 1, .out_num = 1,
        .filter_length = 2,
        .sample_rate = OMI_SAMPLE_RATE_HZ,
        .caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT,
        .mode = AEC_MODE_VOIP_LOW_COST,
        .nlp_level = AEC_NLP_LEVEL_AGGR,
    };
    s.aec = aec_create_from_config(&cfg);
    if (s.aec != NULL) {
        s.chunk = aec_get_chunksize(s.aec);
        s.in_mic  = aligned(AEC_RING_CAP);
        s.in_ref  = aligned(AEC_RING_CAP);
        s.out_buf = aligned(AEC_RING_CAP);
        if (!s.in_mic || !s.in_ref || !s.out_buf) {
            ESP_LOGE(TAG, "ring alloc failed — AEC NOT running (reported via _ok(); caller must gate TX)");
            s.aec = NULL;
        } else {
            ESP_LOGI(TAG, "esp-sr AEC up (chunk=%d, VOIP_LOW_COST, flen=2, internal RAM)", s.chunk);
        }
    } else {
        ESP_LOGE(TAG, "aec_create failed — AEC NOT running (reported via _ok(); caller must gate TX)");
    }
    s.in_count = s.out_count = 0;
    omi_echo_noise_port p = { .ctx = &s, .process = process };
    return p;
}

bool omi_esp32s3_echo_noise_espsr_ok(void)
{
    return s.aec != NULL;
}
