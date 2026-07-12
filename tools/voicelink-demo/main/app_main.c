// voicelink-demo — voice over ESP-NOW; the receiver streams audio out USB-serial so a laptop
// can record it to WAV (no speaker needed to "hear" the link).
//
// Both boards run this SAME firmware:
//   TX: INMP441 mic → capture pipeline → 8 kHz → G.711 µ-law (1 byte/sample) → ESP-NOW broadcast.
//   RX: ESP-NOW recv → StreamBuffer → UART0 raw µ-law bytes (binary-clean console).
// µ-law @ 8 kHz = 8 KB/s, which fits the default 115200 console (16-bit PCM would not). It is
// telephone quality — fine for "does my voice cross the room". Demo scope only: no FEC/
// concealment, no crypto, in-room range. The product path is Opus + TDMA + self-heal.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_log.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_vfs_dev.h"

#define SAMPLE_RATE   8000          /* telephone band; 8 KB/s µ-law fits 115200 */
#define CHUNK         240           /* µ-law samples/packet = 240 B (< 250 B ESP-NOW payload) */
#define OMI_MIC_GAIN  5
#define I2S_BCLK      GPIO_NUM_42
#define I2S_WS        GPIO_NUM_41
#define I2S_DIN       GPIO_NUM_21
#define ESPNOW_CH     1

static i2s_chan_handle_t s_rx;
static StreamBufferHandle_t s_stream;
static const uint8_t BCAST[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

typedef struct __attribute__((packed)) {
    uint16_t seq;
    uint8_t  ulaw[CHUNK];
} voice_pkt_t;

/* ---- G.711 µ-law encode ---- */
static uint8_t linear2ulaw(int16_t pcm)
{
    const int BIAS = 0x84, CLIP = 32635;
    int sign = (pcm >> 8) & 0x80;
    if (sign) pcm = -pcm;
    if (pcm > CLIP) pcm = CLIP;
    pcm += BIAS;
    int exponent = 7;
    for (int mask = 0x4000; (pcm & mask) == 0 && exponent > 0; exponent--, mask >>= 1) { }
    int mantissa = (pcm >> (exponent + 3)) & 0x0F;
    return (uint8_t)~(sign | (exponent << 4) | mantissa);
}

/* Soft peak limiter: unity gain below the knee, 4:1 compression above it toward a ceiling just
 * under the µ-law max. Tames breath/plosive/door transients that would clip, WITHOUT touching
 * whisper-level content — a fixed gain can't do that (lower it and quiet speech vanishes). */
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

/* ---- INMP441 capture (validated pipeline, 32-bit → DC-block → gain → soft limit → int16) ---- */
static void i2s_start(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&cc, NULL, &s_rx));
    i2s_std_config_t std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = I2S_BCLK, .ws = I2S_WS,
                      .dout = I2S_GPIO_UNUSED, .din = I2S_DIN },
    };
    std.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));
}

static int mic_read(int16_t *pcm)
{
    static int32_t hpx, hpy;
    static int32_t raw[CHUNK];
    size_t got = 0;
    if (i2s_channel_read(s_rx, raw, sizeof(raw), &got, portMAX_DELAY) != ESP_OK) {
        return 0;
    }
    int n = (int)(got / sizeof(int32_t));
    for (int i = 0; i < n; i++) {
        int32_t s = raw[i] >> 8;
        int32_t y = s - hpx + hpy - (hpy >> 7);   /* DC block */
        hpx = s; hpy = y;
        pcm[i] = soft_limit(y >> OMI_MIC_GAIN);
    }
    return n;
}

/* ---- ESP-NOW ---- */
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    (void)info;
    if (len <= (int)sizeof(uint16_t)) {
        return;
    }
    const voice_pkt_t *p = (const voice_pkt_t *)data;
    xStreamBufferSend(s_stream, p->ulaw, len - (int)sizeof(uint16_t), 0);
}

static void wifi_espnow_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_channel(ESPNOW_CH, WIFI_SECOND_CHAN_NONE));

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_recv));
    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, BCAST, 6);
    peer.channel = ESPNOW_CH;
    peer.ifidx   = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

static void tx_task(void *arg)
{
    (void)arg;
    static int16_t tmp[CHUNK];
    voice_pkt_t pkt;
    pkt.seq = 0;
    while (1) {
        int n = mic_read(tmp);
        if (n == CHUNK) {
            for (int i = 0; i < CHUNK; i++) {
                pkt.ulaw[i] = linear2ulaw(tmp[i]);
            }
            esp_now_send(BCAST, (uint8_t *)&pkt, sizeof(uint16_t) + CHUNK);
            pkt.seq++;
        }
    }
}

void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    printf("\n===== voicelink-demo =====\n");
    printf("[INFO] G.711 u-law %d Hz over ESP-NOW ch%d; both boards TX mic + RX->UART\n",
           SAMPLE_RATE, ESPNOW_CH);

    s_stream = xStreamBufferCreate(32 * 1024, 1);
    i2s_start();
    wifi_espnow_start();
    xTaskCreatePinnedToCore(tx_task, "tx", 4096, NULL, 5, NULL, 1);

    /* Everything after the marker is raw µ-law. Switch the console to binary (no CR insertion),
     * unbuffered, and silence logs so nothing corrupts the stream. */
    printf("OMIVOICE-ULAW-8000\n");
    fflush(stdout);
    uart_vfs_dev_port_set_tx_line_endings(UART_NUM_0, ESP_LINE_ENDINGS_LF);
    setvbuf(stdout, NULL, _IONBF, 0);
    esp_log_level_set("*", ESP_LOG_NONE);

    static uint8_t buf[512];
    while (1) {
        size_t got = xStreamBufferReceive(s_stream, buf, sizeof(buf), portMAX_DELAY);
        if (got) {
            fwrite(buf, 1, got, stdout);
        }
    }
}
