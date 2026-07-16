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
#include "esp_mac.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"

/* Bluetooth name — PER-UNIT UNIQUE: "Voxroam-XXXX", XXXX = the last two bytes of this chip's BT
 * MAC. A fixed name made every unit look identical to a phone, so testing a second one meant
 * forgetting the first (two "voxroam" entries cannot be told apart, and a phone will happily
 * reconnect to the wrong one). Same scheme the S3's provisioning SSID already uses
 * (mesh-node/main/provisioning.c → "Voxroam-%02X%02X") — one convention, not two.
 *
 * Note the suffix is this CHIP's MAC, so a kit's classic and its S3 show different suffixes;
 * they are different radios and cannot know each other's MAC without being told. What matters is
 * that no two units collide on the phone's pairing list. */
#define DEV_NAME_MAX 24
static char s_dev_name[DEV_NAME_MAX];

#define OUT_RATE     16000

/* consumer-side I2S master out + PRIO — pins per hardware/schematics/devkitc-digital/wiring.md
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

/* AVRCP absolute volume: the phone's volume slider sends SET_ABSOLUTE_VOLUME over AVRCP-TG and
 * expects THIS sink to apply it (no pre-scaling of the audio). 0..127 -> linear gain on the output. */
static volatile int s_volume = 96;   /* ~75% default until the phone sets it */

static void avrc_ct_cb(esp_avrc_ct_cb_event_t e, esp_avrc_ct_cb_param_t *p) { (void)e; (void)p; }

static void avrc_tg_cb(esp_avrc_tg_cb_event_t event, esp_avrc_tg_cb_param_t *p)
{
    switch (event) {
    case ESP_AVRC_TG_SET_ABSOLUTE_VOLUME_CMD_EVT:
        s_volume = p->set_abs_vol.volume & 0x7f;
        printf("[INFO] phone volume -> %d/127\n", s_volume);
        break;
    case ESP_AVRC_TG_REGISTER_NOTIFICATION_EVT:
        if (p->reg_ntf.event_id == ESP_AVRC_RN_VOLUME_CHANGE) {
            esp_avrc_rn_param_t rn = { .volume = (uint8_t)s_volume };
            esp_avrc_tg_send_rn_rsp(ESP_AVRC_RN_VOLUME_CHANGE, ESP_AVRC_RN_RSP_INTERIM, &rn);
        }
        break;
    default:
        break;
    }
}

/* --- Anti-aliasing low-pass (4th-order Butterworth = 2 biquads) applied to the mono stream at the
 * INPUT rate before decimation to 16 kHz. Without it, the ~2.76:1 downsample (44.1->16 kHz) folds
 * everything above 8 kHz — sibilants especially — back into the band as hiss. Cutoff ~7 kHz, just
 * under the 16 kHz output's 8 kHz Nyquist. Direct-form-II transposed, float (ESP32 has an FPU). */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } biquad_t;

static inline float bq_step(biquad_t *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

static void bq_design_lp(biquad_t *f, float fc, float fs, float q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float c = cosf(w0), s = sinf(w0), alpha = s / (2.0f * q);
    float a0 = 1.0f + alpha;
    f->b0 = (1.0f - c) * 0.5f / a0;
    f->b1 = (1.0f - c) / a0;
    f->b2 = f->b0;
    f->a1 = (-2.0f * c) / a0;
    f->a2 = (1.0f - alpha) / a0;
    /* state (z1,z2) preserved across redesigns so the stream stays continuous */
}

#ifdef CLASSIC_TAP
/* G.711 µ-law (matches tools/record-wav.py) — used only for the diagnostic UART tap. */
static uint8_t classic_ulaw(int16_t pcm)
{
    const int BIAS = 0x84, CLIP = 32635;
    int sign = (pcm >> 8) & 0x80;
    if (sign) pcm = -pcm;
    if (pcm > CLIP) pcm = CLIP;
    pcm += BIAS;
    int e = 7;
    for (int mask = 0x4000; (pcm & mask) == 0 && e > 0; e--, mask >>= 1) { }
    int mant = (pcm >> (e + 3)) & 0x0F;
    return (uint8_t)~(sign | (e << 4) | mant);
}
#endif

/* --- Audio: dequeue PCM -> mono -> anti-alias LP -> linear-resample to 16 kHz -> I2S out --- */
static void audio_task(void *arg)
{
    (void)arg;
    double  t = 0.0;      /* fractional read position; index -1 == prev (carryover) */
    int16_t prev = 0;
    int16_t obuf[512];
    int     oi = 0;
    size_t  written;
#ifdef CLASSIC_TAP
    /* Stream the resampled 16 kHz output as 8 kHz µ-law (every 2nd sample) over the console UART —
     * exactly what this chip produces, before the I2S bridge. record-wav.py captures it. */
    printf("OMIVOICE-ULAW-8000\n");
    fflush(stdout);
    uart_vfs_dev_port_set_tx_line_endings(UART_NUM_0, ESP_LINE_ENDINGS_LF);
    setvbuf(stdout, NULL, _IONBF, 0);
    static uint8_t tapbuf[256];
    int tap_i = 0, tap_tog = 0;
#endif

    static int16_t m[4096];               /* filtered mono chunk (<= 16 KB ringbuf / 4 B per frame) */
    static biquad_t lpa = {0}, lpb = {0};  /* 4th-order Butterworth: Q = 0.5412, 1.3066 */
    int designed_rate = 0;

    for (;;) {
        size_t n = 0;
        int16_t *pcm = (int16_t *)xRingbufferReceive(s_rb, &n, pdMS_TO_TICKS(200));
        if (pcm == NULL) continue;
        int frames = (int)(n / 4);                 /* 16-bit stereo = 4 bytes/frame */
        if (frames < 1) { vRingbufferReturnItem(s_rb, pcm); continue; }
        if (frames > 4096) frames = 4096;          /* ringbuf is 16 KB → never exceeds, guard anyway */

        if (s_in_rate != designed_rate) {           /* (re)design when the SBC rate changes */
            float fc = 7000.0f;
            bq_design_lp(&lpa, fc, (float)s_in_rate, 0.54120f);
            bq_design_lp(&lpb, fc, (float)s_in_rate, 1.30656f);
            designed_rate = s_in_rate;
        }
        /* downmix to mono and low-pass, once per input sample, in order (filter needs continuity) */
        for (int i = 0; i < frames; i++) {
            float x = 0.5f * (float)((int)pcm[2 * i] + pcm[2 * i + 1]);
            x = bq_step(&lpb, bq_step(&lpa, x));
            int v = (int)lrintf(x);
            m[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }

        double step = (double)s_in_rate / OUT_RATE;
        while (t < (double)(frames - 1)) {          /* stop before needing m[frames] */
            int i = (int)floor(t);
            double frac = t - i;
            int16_t s0 = (i < 0) ? prev : m[i];
            int16_t s1 = m[i + 1];
            int16_t osamp = (int16_t)(s0 + (s1 - s0) * frac);
            osamp = (int16_t)(((int32_t)osamp * s_volume) / 127);   /* AVRCP phone volume (0..127) */
#ifdef CLASSIC_TAP
            if (tap_tog ^= 1) {                      /* every 2nd sample: 16 kHz -> 8 kHz */
                tapbuf[tap_i++] = classic_ulaw(osamp);
                if (tap_i == 256) { fwrite(tapbuf, 1, 256, stdout); tap_i = 0; }
            }
#endif
            obuf[oi++] = osamp; obuf[oi++] = osamp;   /* duplicate into L+R so the S3 gets it on either slot */
            if (oi == 512) {                          /* 256 stereo frames */
                i2s_channel_write(s_tx, obuf, sizeof(obuf), &written, portMAX_DELAY);
                s_out_samples += 256; oi = 0;
            }
            t += step;
        }
        prev = m[frames - 1];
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
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = BRIDGE_BCLK, .ws = BRIDGE_WS,
                      .dout = BRIDGE_DOUT, .din = I2S_GPIO_UNUSED, .invert_flags = {0} },
    };
    sc.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;   /* explicit: match the S3 slave exactly */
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

#ifdef CLASSIC_TESTGEN
    /* Build with -DCLASSIC_TESTGEN=1: emit a known 16-bit ramp (0,1,2,3,…) over the I2S bridge with
     * NO Bluetooth, so the S3 side can be captured and the exact framing transform (byte order,
     * slot doubling, bit shift) read straight off the counter. Does not return. */
    i2s_out_init();
    printf("[TESTGEN] 16-bit ramp over I2S bridge at %d Hz, no BT\n", OUT_RATE);
    {
        int16_t tb[512];        /* 256 stereo frames: counter duplicated into L+R */
        uint16_t c = 0;
        size_t wr;
        for (;;) {
            for (int i = 0; i < 256; i++) { int16_t v = (int16_t)(c++); tb[2 * i] = v; tb[2 * i + 1] = v; }
            i2s_channel_write(s_tx, tb, sizeof(tb), &wr, portMAX_DELAY);
        }
    }
#endif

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

    /* Name this unit from its own BT MAC — see s_dev_name. Read AFTER the controller is up so the
     * BT MAC is the real one (it is the base MAC + 2, not the WiFi MAC). */
    uint8_t btmac[6];
    ESP_ERROR_CHECK(esp_read_mac(btmac, ESP_MAC_BT));
    snprintf(s_dev_name, sizeof(s_dev_name), "Voxroam-%02X%02X", btmac[4], btmac[5]);
    ESP_ERROR_CHECK(esp_bt_gap_set_device_name(s_dev_name));
    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;    /* SSP "Just Works" */
    ESP_ERROR_CHECK(esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap)));

    ESP_ERROR_CHECK(esp_avrc_ct_init());
    ESP_ERROR_CHECK(esp_avrc_ct_register_callback(avrc_ct_cb));
    ESP_ERROR_CHECK(esp_avrc_tg_init());
    ESP_ERROR_CHECK(esp_avrc_tg_register_callback(avrc_tg_cb));
    /* Advertise VOLUME_CHANGE so the phone routes its volume slider here as absolute volume. */
    esp_avrc_rn_evt_cap_mask_t vol_cap = {0};
    esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &vol_cap, ESP_AVRC_RN_VOLUME_CHANGE);
    ESP_ERROR_CHECK(esp_avrc_tg_set_rn_evt_cap(&vol_cap));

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
    printf("[READY] discoverable as \"%s\" — pair your phone and play audio (nav/any)\n", s_dev_name);
}
