/*
 * Audio port — I2S full-duplex, 16 kHz mono. First-attempt implementation (compiles; verify
 * on board). Pins per wiring.md: BCLK=42, WS=41, DIN=21 (INMP441), DOUT=14 (MAX98357A);
 * GPIO11 drives the amp SD_MODE (high = enabled, Left slot).
 *
 * UNVERIFIED until run on silicon. The loopback bring-up (app_main audio_task) can read as
 * SILENT or QUIET for two well-known INMP441 reasons — both are staged below as build-time
 * knobs so a fix is a one-line flip + re-flash, not a bench rewrite. See the audio bring-up
 * notes in mesh-node/README.md.
 */
#include "omi_port_esp32s3.h"

#include "freertos/FreeRTOS.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "audio";

#define I2S_BCLK   GPIO_NUM_42
#define I2S_WS     GPIO_NUM_41
#define I2S_DIN    GPIO_NUM_21   /* from INMP441 */
#define I2S_DOUT   GPIO_NUM_14   /* to MAX98357A */
#define AMP_SD     GPIO_NUM_11   /* MAX98357A SD_MODE: high = on + Left */
#define SAMPLE_RATE 16000
#define I2S_MAX_FRAME 480        /* up to 30 ms @ 16 kHz; sizes the 32-bit staging buffers */

/* ---- Bench-tunable knobs (flip if the loopback is silent/quiet, then re-flash) -----------
 *
 * OMI_I2S_SLOT — which slot the mic (L/R=GND) and amp (SD_MODE=high) sit on. LEFT matches
 *   wiring.md. If the loopback is DEAD SILENT, try I2S_STD_SLOT_RIGHT — a mono-default slot
 *   that doesn't match the mic's slot is the #1 INMP441 silence cause. (Now set explicitly
 *   rather than relying on the mono-mode default — that alone may be the fix.)
 *
 * OMI_I2S_32BIT_MIC — 0 = 16-bit read (first attempt; grabs only the top 16 of the mic's
 *   24-bit MSB-first word → often QUIET/NOISY). 1 = 32-bit read + right-shift to recover the
 *   sample. In full-duplex TX and RX share slot width, so 32-bit mode also widens playback.
 *
 * OMI_I2S_MIC_SHIFT — 32-bit mode only. Smaller = louder (INMP441 is quiet). Tune 11–16.
 */
#define OMI_I2S_SLOT       I2S_STD_SLOT_LEFT
#define OMI_I2S_32BIT_MIC  0
#define OMI_I2S_MIC_SHIFT  13

#if OMI_I2S_32BIT_MIC
#define OMI_I2S_BITS I2S_DATA_BIT_WIDTH_32BIT
#else
#define OMI_I2S_BITS I2S_DATA_BIT_WIDTH_16BIT
#endif

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static bool s_started;

static void audio_start(void)
{
    if (s_started) {
        return;
    }

    gpio_set_direction(AMP_SD, GPIO_MODE_OUTPUT);
    gpio_set_level(AMP_SD, 1);  /* enable amp, select Left (matches the mic's Left slot) */

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_tx, &s_rx));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(OMI_I2S_BITS, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCLK,
            .ws = I2S_WS,
            .dout = I2S_DOUT,
            .din = I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    std_cfg.slot_cfg.slot_mask = OMI_I2S_SLOT;  /* explicit — see OMI_I2S_SLOT note above */

    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));

    s_started = true;
    ESP_LOGI(TAG, "I2S full-duplex up at %d Hz (mic DIN=%d, amp DOUT=%d, %d-bit slot)",
             SAMPLE_RATE, I2S_DIN, I2S_DOUT, (OMI_I2S_BITS == I2S_DATA_BIT_WIDTH_32BIT) ? 32 : 16);
}

static int capture(void *ctx, int16_t *pcm, int frame_samples)
{
    (void)ctx;
#if OMI_I2S_32BIT_MIC
    if (frame_samples > I2S_MAX_FRAME) {
        return -1;
    }
    int32_t raw[I2S_MAX_FRAME];
    size_t want = (size_t)frame_samples * sizeof(int32_t);
    size_t got = 0;
    if (i2s_channel_read(s_rx, raw, want, &got, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    int n = (int)(got / sizeof(int32_t));
    for (int i = 0; i < n; i++) {
        pcm[i] = (int16_t)(raw[i] >> OMI_I2S_MIC_SHIFT);
    }
    return n;
#else
    size_t want = (size_t)frame_samples * sizeof(int16_t);
    size_t got = 0;
    if (i2s_channel_read(s_rx, pcm, want, &got, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(got / sizeof(int16_t));
#endif
}

static int playback(void *ctx, const int16_t *pcm, int frame_samples)
{
    (void)ctx;
#if OMI_I2S_32BIT_MIC
    if (frame_samples > I2S_MAX_FRAME) {
        return -1;
    }
    int32_t wide[I2S_MAX_FRAME];
    for (int i = 0; i < frame_samples; i++) {
        wide[i] = (int32_t)pcm[i] << 16;  /* 16-bit sample into the top of a 32-bit slot */
    }
    size_t want = (size_t)frame_samples * sizeof(int32_t);
    size_t put = 0;
    if (i2s_channel_write(s_tx, wide, want, &put, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(put / sizeof(int32_t));
#else
    size_t want = (size_t)frame_samples * sizeof(int16_t);
    size_t put = 0;
    if (i2s_channel_write(s_tx, pcm, want, &put, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(put / sizeof(int16_t));
#endif
}

omi_audio_port omi_esp32s3_audio(void)
{
    audio_start();
    omi_audio_port p = { .ctx = NULL, .capture = capture, .playback = playback };
    return p;
}
