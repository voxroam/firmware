/*
 * Audio port — I2S full-duplex, 16 kHz mono, passive-I2S digital front-end
 * (INMP441 mic + MAX98357A amp). Pins come from the selected board target
 * (targets/board_*.h via omi_board.h), not hard-coded here.
 *
 * INMP441 capture pipeline validated on bench 2026-07-12 with both mics
 * (tools/smoke-tests/mic-check). The mic outputs 24-bit MSB-first samples in a 32-bit slot AND
 * carries a large low-frequency/DC component. A plain right-shift (the earlier attempt)
 * overflows on loud frames and leaves a huge DC offset that Opus/AEC cannot use. Verified chain:
 *   32-bit read → (raw>>8) 24-bit sample → DC-block HPF → gain → clamp int16.
 * Playback (MAX98357A) is still UNVERIFIED — needs the amp + speaker on the bench.
 */
#include "omi_port_esp32s3.h"

#include "freertos/FreeRTOS.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "omi_board.h"

/* This file is the passive-I2S (INMP441 + MAX98357A) backend. An analog-codec board (ES8388)
 * needs a different backend — I2C register init + MCLK — so building it here would drive codec
 * pins as raw I2S. Fail loud instead of falling through onto the wrong front-end. */
#if !defined(OMI_AUDIO_FRONTEND_DIGITAL)
#  error "audio_i2s.c is the digital (INMP441+MAX98357A) backend; the selected board uses an analog codec front-end — implement audio_es8388.c for it."
#endif

static const char *TAG = "audio";

#define SAMPLE_RATE 16000
#define I2S_MAX_FRAME 480        /* up to 30 ms @ 16 kHz; sizes the 32-bit staging buffers */

/* ---- INMP441 capture tuning (see tools/smoke-tests/mic-check) ----
 * OMI_I2S_SLOT  LEFT matches the mic's L/R→GND wiring. Dead-silent capture ⇒ try RIGHT.
 * OMI_MIC_GAIN  post-DC-block right-shift; smaller = louder. 5 ≈ normal speech near half scale
 *               (AGC runs downstream in the real pipeline; this is only the fixed capture gain).
 */
#define OMI_I2S_SLOT   I2S_STD_SLOT_LEFT
#define OMI_MIC_GAIN   5

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static bool s_started;

/* RX DMA overflow count. The driver raises this when captured mic samples arrive with no free
 * DMA buffer to land in — i.e. the audio task did not read fast enough and REAL MIC AUDIO WAS
 * DISCARDED. It is silent by construction: capture() blocks on portMAX_DELAY so it never returns
 * short, the sequence numbers stay contiguous, and the receiver has no way to know a chunk went
 * missing — no gap, so nothing to conceal. The stream simply has a splice in it, which is a
 * click. Counting this turns "unexplained ~47/50 fps" into a measurement. */
static volatile uint32_t s_rx_ovf;

static bool IRAM_ATTR on_rx_ovf(i2s_chan_handle_t h, i2s_event_data_t *e, void *user)
{
    (void)h; (void)e; (void)user;
    s_rx_ovf++;
    return false;   /* no task woken */
}

uint32_t omi_esp32s3_audio_rx_ovf(void)
{
    return s_rx_ovf;
}

/* Soft peak limiter for the capture stage: unity gain below the knee, 4:1 compression above it
 * toward a ceiling below full scale. Tames breath/plosive transients that would otherwise clip,
 * without pulling down quiet (whisper-level) speech. AGC runs downstream of this in the product. */
static inline int16_t soft_limit(int32_t v)
{
    const int32_t KNEE = 22000, CEIL = 32000;
    int32_t a = v < 0 ? -v : v;
    if (a > KNEE) {
        a = KNEE + ((a - KNEE) >> 2);
        if (a > CEIL) a = CEIL;
    }
    return (int16_t)(v < 0 ? -a : a);
}

static void audio_start(void)
{
    if (s_started) {
        return;
    }

    gpio_set_direction(OMI_PIN_AMP_SD, GPIO_MODE_OUTPUT);
    gpio_set_level(OMI_PIN_AMP_SD, 1);  /* enable amp, select Left (matches the mic's Left slot) */

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_tx, &s_rx));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = OMI_PIN_I2S_BCLK,
            .ws = OMI_PIN_I2S_WS,
            .dout = OMI_PIN_I2S_DOUT,
            .din = OMI_PIN_I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    std_cfg.slot_cfg.slot_mask = OMI_I2S_SLOT;

    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std_cfg));

    /* Must be registered before enable. See s_rx_ovf — this is the only way a dropped mic chunk
     * is observable at all; every other counter downstream reads perfectly healthy through it. */
    i2s_event_callbacks_t cbs = { .on_recv_q_ovf = on_rx_ovf };
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(s_rx, &cbs, NULL));

    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));

    s_started = true;
    ESP_LOGI(TAG, "I2S full-duplex up at %d Hz on board %s (mic DIN=%d, amp DOUT=%d, 32-bit slot)",
             SAMPLE_RATE, OMI_BOARD_NAME, OMI_PIN_I2S_DIN, OMI_PIN_I2S_DOUT);
}

static int capture(void *ctx, int16_t *pcm, int frame_samples)
{
    (void)ctx;
    static int32_t hpx, hpy;   /* DC-block filter state, persists across frames */
    static int32_t raw[I2S_MAX_FRAME];   /* off-stack: 1.9 KB would overflow the audio task */
    if (frame_samples > I2S_MAX_FRAME) {
        return -1;
    }
    size_t want = (size_t)frame_samples * sizeof(int32_t);
    size_t got = 0;
    if (i2s_channel_read(s_rx, raw, want, &got, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    int n = (int)(got / sizeof(int32_t));
    for (int i = 0; i < n; i++) {
        int32_t s = raw[i] >> 8;                  /* 32-bit slot → 24-bit sample */
        int32_t y = s - hpx + hpy - (hpy >> 7);   /* 1st-order DC blocker (~20 Hz @ 16 kHz) */
        hpx = s; hpy = y;
        pcm[i] = soft_limit(y >> OMI_MIC_GAIN);
    }
    return n;
}

static int playback(void *ctx, const int16_t *pcm, int frame_samples)
{
    (void)ctx;
    static int32_t wide[I2S_MAX_FRAME];   /* off-stack, single audio task */
    if (frame_samples > I2S_MAX_FRAME) {
        return -1;
    }
    for (int i = 0; i < frame_samples; i++) {
        wide[i] = (int32_t)pcm[i] << 16;  /* 16-bit sample into the top of a 32-bit slot */
    }
    size_t want = (size_t)frame_samples * sizeof(int32_t);
    size_t put = 0;
    if (i2s_channel_write(s_tx, wide, want, &put, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(put / sizeof(int32_t));
}

omi_audio_port omi_esp32s3_audio(void)
{
    audio_start();
    omi_audio_port p = { .ctx = NULL, .capture = capture, .playback = playback };
    return p;
}
