// mic-check smoke test — validate the INMP441 capture path and tune its slot/bit-width.
// Reads I2S RX from the mic and prints a live level meter. No amp/speaker needed — this is
// the input half of the audio path only. Tap or talk at the mic and the bar should jump.
//
// The three knobs below mirror platform/esp32s3/audio_i2s.c exactly, so a value that works
// here is the value to set there:
//   OMI_I2S_SLOT       LEFT matches the mic's L/R→GND wiring. If the level stays DEAD at 0
//                      with sound present, flip to I2S_STD_SLOT_RIGHT (mono-slot mismatch is
//                      the #1 INMP441 silence cause).
//   OMI_I2S_32BIT_MIC  0 = 16-bit read (grabs only the top 16 of the mic's 24-bit MSB-first
//                      word → often QUIET). 1 = 32-bit read + right-shift to recover the sample.
//   OMI_I2S_MIC_SHIFT  32-bit mode only. Smaller = louder. Tune 11–16.
//
// Wire (F-F jumpers, no board needed): VDD→3V3, GND→GND, L/R→GND, SCK→GPIO42, WS→GPIO41, SD→GPIO21.

#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "driver/i2s_std.h"

#define I2S_BCLK    GPIO_NUM_42   /* mic SCK */
#define I2S_WS      GPIO_NUM_41   /* mic WS  */
#define I2S_DIN     GPIO_NUM_21   /* mic SD  */
#define SAMPLE_RATE 16000
#define FRAME       320           /* 20 ms @ 16 kHz */

/* ---- tuning knobs (keep in sync with platform/esp32s3/audio_i2s.c) ---- */
#define OMI_I2S_SLOT       I2S_STD_SLOT_LEFT
#define OMI_I2S_32BIT_MIC  1
#define OMI_I2S_MIC_SHIFT  16   /* (unused in the DC-block path below; kept for the 16-bit path) */
// Correct INMP441 pipeline: 32-bit read → 24-bit sample → DC-block (int32) → gain → clamp int16.
#define OMI_MIC_GAIN       5    /* post-DC-block right-shift; smaller = louder */

#if OMI_I2S_32BIT_MIC
#define OMI_I2S_BITS I2S_DATA_BIT_WIDTH_32BIT
#else
#define OMI_I2S_BITS I2S_DATA_BIT_WIDTH_16BIT
#endif

static i2s_chan_handle_t s_rx;

static void i2s_start(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &s_rx));   /* RX only */

    i2s_std_config_t std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(OMI_I2S_BITS, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCLK,
            .ws   = I2S_WS,
            .dout = I2S_GPIO_UNUSED,
            .din  = I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    std.slot_cfg.slot_mask = OMI_I2S_SLOT;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));
}

static int32_t g_raw[FRAME];   /* last raw 32-bit frame, for the hex dump */

static int capture(int16_t *pcm)
{
#if OMI_I2S_32BIT_MIC
    size_t got = 0;
    if (i2s_channel_read(s_rx, g_raw, FRAME * sizeof(int32_t), &got, portMAX_DELAY) != ESP_OK) return -1;
    int n = (int)(got / sizeof(int32_t));
    for (int i = 0; i < n; i++) pcm[i] = (int16_t)(g_raw[i] >> OMI_I2S_MIC_SHIFT);
    return n;
#else
    size_t got = 0;
    if (i2s_channel_read(s_rx, pcm, FRAME * sizeof(int16_t), &got, portMAX_DELAY) != ESP_OK) return -1;
    return (int)(got / sizeof(int16_t));
#endif
}

void app_main(void)
{
    printf("\n===== INMP441 mic-check =====\n");
    printf("[INFO] pins BCLK=%d WS=%d DIN=%d  rate=%d Hz\n", I2S_BCLK, I2S_WS, I2S_DIN, SAMPLE_RATE);
    printf("[INFO] mode=%d-bit slot=%s shift=%d\n",
           OMI_I2S_32BIT_MIC ? 32 : 16,
           OMI_I2S_SLOT == I2S_STD_SLOT_LEFT ? "LEFT" : "RIGHT",
           OMI_I2S_MIC_SHIFT);
    printf("[INFO] tap or talk at the mic — the bar should jump.\n");
    printf("[INFO] dead silent? flip OMI_I2S_SLOT to RIGHT.  quiet/noisy? set OMI_I2S_32BIT_MIC 1, tune MIC_SHIFT.\n\n");

    i2s_start();

    static int16_t pcm[FRAME];
    int announced = 0, frames = 0;
    int32_t hpx = 0, hpy = 0;   /* DC-blocking high-pass state (~20 Hz corner @ 16 kHz) */
    while (1) {
        int n = capture(pcm);
        if (n <= 0) { printf("[FAIL] i2s read error (%d)\n", n); vTaskDelay(pdMS_TO_TICKS(200)); continue; }

        int32_t peak = 0;
        int64_t sumsq = 0, sum = 0;
        for (int i = 0; i < n; i++) {
            int32_t s = g_raw[i] >> 8;                 /* 32-bit slot → 24-bit sample */
            int32_t y = s - hpx + hpy - (hpy >> 7);    /* DC blocker (int32, ~20 Hz corner) */
            hpx = s; hpy = y;
            int32_t v = y >> OMI_MIC_GAIN;             /* scale AC to int16 */
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            sum += v;
            int32_t a = v < 0 ? -v : v;
            if (a > peak) peak = a;
            sumsq += (int64_t)v * v;
        }
        int rms = (int)sqrt((double)sumsq / n);
        int dc  = (int)(sum / n);

        if (++frames % 10 == 0) {   /* ~200 ms */
            int bars = peak / 400; if (bars > 40) bars = 40;
            char bar[41];
            for (int i = 0; i < 40; i++) bar[i] = i < bars ? '#' : '.';
            bar[40] = 0;
            printf("[LVL] |%s| peak=%5d rms=%5d dc=%6d\n", bar, (int)peak, rms, dc);
#if OMI_I2S_32BIT_MIC
            printf("[RAW] %08lx %08lx %08lx %08lx %08lx %08lx\n",
                   (unsigned long)g_raw[0], (unsigned long)g_raw[1], (unsigned long)g_raw[2],
                   (unsigned long)g_raw[3], (unsigned long)g_raw[4], (unsigned long)g_raw[5]);
#endif
        }
        if (!announced && peak > 800) {
            printf("[PASS] mic signal detected (peak=%d) — INMP441 capture path works\n", (int)peak);
            announced = 1;
        }
    }
}
