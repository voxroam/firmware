/*
 * Audio port — I2S full-duplex, 16 kHz mono. First-attempt implementation (compiles; verify
 * on board). Pins per wiring.md: BCLK=42, WS=41, DIN=21 (INMP441), DOUT=14 (MAX98357A);
 * GPIO11 drives the amp SD_MODE (high = enabled, Left slot).
 *
 * UNVERIFIED until run on silicon. KNOWN CAVEAT to confirm on the board: the INMP441 is a
 * 24-bit mic that places data in the upper bits of a 32-bit slot. A 16-bit slot read (as here)
 * may need changing to a 32-bit read + right-shift to recover the sample. Full-duplex shares
 * BCLK/WS, so TX and RX use the same slot width.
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
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCLK,
            .ws = I2S_WS,
            .dout = I2S_DOUT,
            .din = I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));

    s_started = true;
    ESP_LOGI(TAG, "I2S full-duplex up at %d Hz (mic DIN=%d, amp DOUT=%d)", SAMPLE_RATE,
             I2S_DIN, I2S_DOUT);
}

static int capture(void *ctx, int16_t *pcm, int frame_samples)
{
    (void)ctx;
    size_t want = (size_t)frame_samples * sizeof(int16_t);
    size_t got = 0;
    if (i2s_channel_read(s_rx, pcm, want, &got, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(got / sizeof(int16_t));
}

static int playback(void *ctx, const int16_t *pcm, int frame_samples)
{
    (void)ctx;
    size_t want = (size_t)frame_samples * sizeof(int16_t);
    size_t put = 0;
    if (i2s_channel_write(s_tx, pcm, want, &put, portMAX_DELAY) != ESP_OK) {
        return -1;
    }
    return (int)(put / sizeof(int16_t));
}

omi_audio_port omi_esp32s3_audio(void)
{
    audio_start();
    omi_audio_port p = { .ctx = NULL, .capture = capture, .playback = playback };
    return p;
}
