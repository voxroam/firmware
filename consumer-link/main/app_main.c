/*
 * consumer-link — phone → own-node audio (classic ESP32, Classic BT).
 *
 * A2DP sink: the rider's phone plays nav (and later call audio) to this node. Incoming SBC is
 * decoded by Bluedroid to PCM (44.1/48 kHz stereo); we downmix to mono, resample to 16 kHz, and
 * push it out I2S (master) to the S3 over the Stage-B bridge. A PRIO line signals "streaming" so
 * the S3 only runs bridge-in/ducking when there's audio. See firmware/docs/consumer-link.md.
 *
 * Phase 1: standalone on the classic ESP32 (no bridge wired) — verify by logs (paired, SBC rate,
 * output frames/s). The I2S waveform is confirmed in phase 2 when the S3 receives it.
 *
 * Classic ESP32 ONLY — the S3 has no Classic BT (build errors out on the wrong target).
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"
#include "nvs_flash.h"
#include "esp_err.h"
#include "esp_app_desc.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"

#define DEV_NAME     "voxroam"
#define OUT_RATE     16000

/* consumer-side I2S master out + PRIO — pins per hardware/schematics/wiring-devkitc-digital.md
 * (WROOM GPIO26/25/27 → S3 I2S1 GPIO2/4/5; PRIO GPIO22 → S3 GPIO10). PRIO is ACTIVE-LOW: the S3
 * reads GPIO10 with an internal pull-up, so an absent/off WROOM reads high = "no phone audio". */
#define BRIDGE_BCLK  GPIO_NUM_26
#define BRIDGE_WS    GPIO_NUM_25
#define BRIDGE_DOUT  GPIO_NUM_27
#define PRIO_OUT     GPIO_NUM_22
#define PRIO_ASSERTED    0    /* active-low: streaming */
#define PRIO_DEASSERTED  1    /* idle */

static RingbufHandle_t   s_rb;
static i2s_chan_handle_t s_tx;
static volatile int      s_in_rate = 44100;   /* updated from the A2DP SBC config */
static volatile bool     s_streaming;
static volatile uint32_t s_out_samples;       /* 16 kHz mono samples written (stats) */
static volatile bool     s_connected;

/* --- A2DP: PCM arrives here (BTC task context — stay light: just enqueue) --- */
static void a2d_data_cb(const uint8_t *buf, uint32_t len)
{
    if (s_rb) {
        (void)xRingbufferSend(s_rb, buf, len, 0);   /* drop if full — no backpressure into BT */
    }
}

static void a2d_cb(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p)
{
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        s_connected = (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED);
        printf("[INFO] A2DP %s\n", s_connected ? "CONNECTED" : "disconnected");
        break;
    case ESP_A2D_AUDIO_STATE_EVT:
        s_streaming = (p->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED);
        gpio_set_level(PRIO_OUT, s_streaming ? PRIO_ASSERTED : PRIO_DEASSERTED);
        printf("[INFO] A2DP audio %s (prio %s)\n", s_streaming ? "STARTED" : "stopped",
               s_streaming ? "asserted" : "idle");
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        if (p->audio_cfg.mcc.type == ESP_A2D_MCT_SBC) {
            uint8_t o0 = p->audio_cfg.mcc.cie.sbc[0];
            s_in_rate = (o0 & 0x80) ? 16000 : (o0 & 0x40) ? 32000 :
                        (o0 & 0x20) ? 44100 : (o0 & 0x10) ? 48000 : 44100;
            printf("[INFO] A2DP SBC config: %d Hz stereo -> resample to %d Hz mono\n", s_in_rate, OUT_RATE);
        }
        break;
    default:
        break;
    }
}

static void gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        printf(p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS ? "[INFO] paired with \"%s\"\n"
                                                          : "[WARN] pairing failed for \"%s\"\n",
               p->auth_cmpl.device_name);
        break;
    case ESP_BT_GAP_CFM_REQ_EVT:
        /* Phase-1 bench: auto-accept. PRODUCT: bonded-only + a pairing window (security.md). */
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    default:
        break;
    }
}

/* AVRCP must be initialized even though unused — phones open an AVRCP channel and Bluedroid
 * dereferences the handlers (NULL-deref panic otherwise). Learned in the classic-consumer test. */
static void avrc_ct_cb(esp_avrc_ct_cb_event_t e, esp_avrc_ct_cb_param_t *p) { (void)e; (void)p; }
static void avrc_tg_cb(esp_avrc_tg_cb_event_t e, esp_avrc_tg_cb_param_t *p) { (void)e; (void)p; }

/* --- Audio: dequeue PCM -> mono -> linear-resample to 16 kHz -> I2S out --- */
static inline int16_t mono(const int16_t *s, int i) { return (int16_t)(((int)s[2*i] + s[2*i+1]) >> 1); }

static void audio_task(void *arg)
{
    (void)arg;
    double  t = 0.0;      /* fractional read position; index -1 == prev (carryover) */
    int16_t prev = 0;
    int16_t obuf[512];
    int     oi = 0;
    size_t  written;

    for (;;) {
        size_t n = 0;
        int16_t *pcm = (int16_t *)xRingbufferReceive(s_rb, &n, pdMS_TO_TICKS(200));
        if (pcm == NULL) continue;
        int frames = (int)(n / 4);                 /* 16-bit stereo = 4 bytes/frame */
        if (frames < 1) { vRingbufferReturnItem(s_rb, pcm); continue; }

        double step = (double)s_in_rate / OUT_RATE;
        while (t < (double)(frames - 1)) {          /* stop before needing mono(frames) */
            int i = (int)floor(t);
            double frac = t - i;
            int16_t s0 = (i < 0) ? prev : mono(pcm, i);
            int16_t s1 = mono(pcm, i + 1);
            obuf[oi++] = (int16_t)(s0 + (s1 - s0) * frac);
            if (oi == 512) {
                i2s_channel_write(s_tx, obuf, sizeof(obuf), &written, portMAX_DELAY);
                s_out_samples += 512; oi = 0;
            }
            t += step;
        }
        prev = mono(pcm, frames - 1);
        t   -= frames;
        vRingbufferReturnItem(s_rb, pcm);
    }
}

static void i2s_out_init(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&cc, &s_tx, NULL));
    i2s_std_config_t sc = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(OUT_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = BRIDGE_BCLK, .ws = BRIDGE_WS,
                      .dout = BRIDGE_DOUT, .din = I2S_GPIO_UNUSED, .invert_flags = {0} },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &sc));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
}

static void monitor_task(void *arg)
{
    (void)arg;
    uint32_t last = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        uint32_t now = s_out_samples;
        if (s_connected || now != last) {
            printf("[INFO] out=%lu samples (+%lu/2s = %lu Hz eff) streaming=%d\n",
                   (unsigned long)now, (unsigned long)(now - last),
                   (unsigned long)((now - last) / 2), s_streaming);
        }
        last = now;
    }
}

void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    /* Boot banner — identifies the board + firmware over USB serial (two boards, two ports). */
    const esp_app_desc_t *desc = esp_app_get_description();
    printf("\n########## voxroam · consumer-link (phone A2DP) ##########\n");
    printf("board:  wroom-32 (classic ESP32)    target: %s\n", CONFIG_IDF_TARGET);
    printf("fw:     %s    built %s %s\n", desc->version, desc->date, desc->time);
    printf("#########################################################\n\n");
    if (strcmp(CONFIG_IDF_TARGET, "esp32") != 0) {
        printf("[FATAL] built for %s — A2DP/Classic BT needs the classic ESP32. `idf.py set-target esp32`\n",
               CONFIG_IDF_TARGET);
        return;
    }

    gpio_config_t io = { .pin_bit_mask = 1ULL << PRIO_OUT, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(PRIO_OUT, PRIO_DEASSERTED);   /* idle until audio starts */

    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());

    ESP_ERROR_CHECK(esp_bt_gap_register_callback(gap_cb));
    ESP_ERROR_CHECK(esp_bt_gap_set_device_name(DEV_NAME));
    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;    /* SSP "Just Works" */
    ESP_ERROR_CHECK(esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap)));

    ESP_ERROR_CHECK(esp_avrc_ct_init());
    ESP_ERROR_CHECK(esp_avrc_ct_register_callback(avrc_ct_cb));
    ESP_ERROR_CHECK(esp_avrc_tg_init());
    ESP_ERROR_CHECK(esp_avrc_tg_register_callback(avrc_tg_cb));

    ESP_ERROR_CHECK(esp_a2d_register_callback(a2d_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_register_data_callback(a2d_data_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_init());

    /* Create OUR audio path AFTER Bluedroid has grabbed its memory. On the classic ESP32's tight,
     * fragmented DRAM (largest free blocks ~86 KiB / 111 KiB), allocating the ring buffer + I2S DMA
     * first leaves Bluedroid's A2DP media pool a worse fragment and the SBC decoder reads a bad
     * buffer (LoadProhibited in FindSyncword). The stock a2dp_sink_stream example inits BT first. */
    s_rb = xRingbufferCreate(16 * 1024, RINGBUF_TYPE_BYTEBUF);
    if (s_rb == NULL) { printf("[FATAL] ringbuffer alloc failed\n"); return; }
    i2s_out_init();
    xTaskCreate(audio_task, "audio", 4096, NULL, 6, NULL);
    xTaskCreate(monitor_task, "mon", 3072, NULL, 4, NULL);

    ESP_ERROR_CHECK(esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE));
    printf("[READY] discoverable as \"%s\" — pair your phone and play audio (nav/any)\n", DEV_NAME);
}
