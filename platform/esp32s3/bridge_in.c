/*
 * Stage-B consumer-link bridge input — ESP32-S3 I2S1 slave RX.
 *
 * The classic ESP32 (consumer-link) decodes the phone's Bluetooth audio and streams it here as
 * 16 kHz mono over I2S. That chip is the I2S MASTER, so this port is a SLAVE receiver clocked by
 * the WROOM's BCLK/WS. Pins come from the selected board target (OMI_PIN_BRIDGE_* / OMI_PIN_PRIO_IN
 * in targets/board_*.h), not hard-coded here.
 *
 * A dedicated priority line (OMI_PIN_PRIO_IN, ACTIVE-LOW, read with an internal pull-up) says
 * "phone audio is streaming". An off/absent/unplugged WROOM leaves the line pulled high = inactive
 * — never a false trigger, and never a silent default: if we can't tell, we treat it as no audio.
 *
 * Dual-clock drift: the WROOM samples on its own 16 kHz crystal; the S3 plays out on a different
 * 16 kHz crystal. The I2S1 RX DMA ring IS the elastic buffer that absorbs the difference — the
 * playout tick drains one frame NON-blocking every 20 ms and pads silence on a momentary underrun.
 * Bounded latency, no extra task, no lock (single reader = the audio task).
 */
#include "omi_port_esp32s3.h"

#include "freertos/FreeRTOS.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "omi_board.h"

static const char *TAG = "bridge";

#define BRIDGE_RATE 16000

static i2s_chan_handle_t s_rx;
static bool s_up;

void omi_esp32s3_bridge_start(void)
{
    if (s_up) {
        return;
    }

    /* Priority in: active-low, pulled up so an absent/off WROOM reads "no phone audio". */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << OMI_PIN_PRIO_IN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_SLAVE);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &s_rx));   /* RX only */

    /* Match the consumer-link master exactly: 16-bit mono Philips. */
    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(BRIDGE_RATE),   /* slave clocks off the master; rate informs slot timing */
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = OMI_PIN_BRIDGE_BCLK,
            .ws   = OMI_PIN_BRIDGE_WS,
            .din  = OMI_PIN_BRIDGE_DIN,
            .dout = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));

    s_up = true;
    ESP_LOGI(TAG, "I2S1 bridge-in (slave) up: BCLK=%d WS=%d DIN=%d, PRIO=%d active-low, %d Hz mono",
             OMI_PIN_BRIDGE_BCLK, OMI_PIN_BRIDGE_WS, OMI_PIN_BRIDGE_DIN, OMI_PIN_PRIO_IN, BRIDGE_RATE);
}

bool omi_esp32s3_bridge_active(void)
{
    return s_up && gpio_get_level(OMI_PIN_PRIO_IN) == 0;   /* active-low */
}

int omi_esp32s3_bridge_read(int16_t *dst, int n)
{
    if (!s_up || n <= 0) {
        return 0;
    }
    size_t got = 0;
    /* Non-blocking (timeout 0): take whatever completed DMA buffers hold — the ring is the elastic
     * buffer. ESP_ERR_TIMEOUT just means "not a full frame ready", and `got` still reflects the
     * partial copy; only a hard error voids it. The playout tick must never block on this port. */
    esp_err_t r = i2s_channel_read(s_rx, dst, (size_t)n * sizeof(int16_t), &got, 0);
    if (r != ESP_OK && r != ESP_ERR_TIMEOUT) {
        got = 0;
    }
    int have = (int)(got / sizeof(int16_t));
    for (int i = have; i < n; i++) {
        dst[i] = 0;   /* pad silence on underrun (drift / no data yet) — accounted, not guessed */
    }
    return have;
}
