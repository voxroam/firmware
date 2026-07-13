/*
 * mesh-node entry point (ESP32-S3).
 *
 * Full-duplex voice over the mesh, wiring the platform ports to the portable core pipeline
 * validated on host (host/pipeline_demo.c):
 *
 *   TX (core 1): I2S capture -> AEC(passthrough) -> Opus encode -> AES-CCM seal -> voice frame
 *                -> ESP-NOW broadcast
 *   RX (core 1): ESP-NOW receive -> frame decode -> AES-CCM open -> dedup -> jitter buffer;
 *                playout pops -> Opus decode / PLC conceal -> I2S playback
 *   Mesh (core 0): beacon broadcast (peer presence; timesync/slots/self-heal wired later)
 *
 * Open-mic (no PTT) — correct until a speaker is wired and the echo loop appears; then esp-sr
 * AEC (currently a passthrough stub) replaces the stub to keep full-duplex from howling.
 * 2-node scope: a single jitter buffer tracks the one remote originator. Multi-talker mixing
 * (per-originator buffers) comes with >2 nodes.
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"

#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi/crypto.h"
#include "omi/beacon.h"
#include "omi/opus_codec.h"
#include "omi/voice_frame.h"
#include "omi/dedup.h"
#include "omi/jitter_buffer.h"
#include "omi_port_esp32s3.h"
#include "provisioning.h"

static const char *TAG = "mesh-node";

#ifdef OMI_SYNTH_LOAD
/* Synthetic multi-stream load sweep (build with -DOMI_SYNTH_LOAD): each board emits k faked
 * talkers, k ramping one step per stage off the shared disciplined clock, held at KMAX. Test
 * harness only — never compiled into the product build. */
#ifndef OMI_SYNTH_STAGE_US
#define OMI_SYNTH_STAGE_US 8000000   /* 8 s per k step */
#endif
#ifndef OMI_SYNTH_KMAX
#define OMI_SYNTH_KMAX 10            /* k=1..10 then hold; channel load = kA+kB up to 20 talkers */
#endif
#endif

/* Set once in app_main before the tasks start; read-only thereafter. */
static omi_group g_group;
static bool      g_group_ok;
static uint8_t   g_self_uid;

/* Master election: start as master; stand down when a lower-UID beacon is heard (audio_task RX).
 * mesh_task beacons only while master. Simple bool — a one-cycle race on stand-down is benign. */
static volatile bool g_is_master = true;

/* Platform ports — initialized ONCE in app_main (single-threaded). The _start routines behind
 * these are not safe to call concurrently from both tasks (racing esp_wifi_init aborts). */
static omi_radio_port      g_radio;
static omi_audio_port      g_audio;
static omi_echo_noise_port g_aec;
static omi_clock_port      g_clock;

/* Audio path — full-duplex voice over the mesh, plus RX drain + playout. Core 1.
 * Owns the codec, dedup, and jitter buffer (single task → no locking). */
static void audio_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "audio task up on core %d (full-duplex voice over mesh)", xPortGetCoreID());

    omi_audio_port      audio = g_audio;
    omi_echo_noise_port aec   = g_aec;
    omi_radio_port      radio = g_radio;

    omi_timesync ts;
    omi_timesync_init(&ts);

    omi_opus_encoder *enc = omi_opus_encoder_create();
    omi_opus_decoder *dec = omi_opus_decoder_create();
    if (enc == NULL || dec == NULL) {
        ESP_LOGE(TAG, "opus codec init failed");
        vTaskDelete(NULL);
        return;
    }

    omi_dedup dedup;
    omi_dedup_init(&dedup);
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    /* Off-stack (single audio task) — leaves the 64 KB stack for Opus's deep VAR_ARRAYS. */
    static int16_t mic[OMI_FRAME_SAMPLES];
    static int16_t ref[OMI_FRAME_SAMPLES];   /* speaker reference for AEC — wired when AEC lands */
    static int16_t out[OMI_FRAME_SAMPLES];
    static uint8_t opus[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t sealed[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t wire[OMI_VOICE_MAX_WIRE];
    static uint8_t rx[256];

    uint32_t tx_seq = 0;
    size_t   pushes = 0;
    const size_t START_DEPTH = 3;   /* ~60 ms playout cushion before draining the jitter buffer */

    uint32_t st_tx = 0, st_dec = 0, st_conceal = 0;
    uint32_t st_rx_ok = 0;                                 /* opened+deduped frames/s (true RX-good) */
    uint32_t drops_prev = omi_esp32s3_radio_rx_drops();    /* RX-queue overflow, per-second delta */
    int64_t  st_t = esp_timer_get_time();

    /* Soft-TDMA jitter measurement: inter-arrival of the peer's voice frames, timestamped at the
     * ESP-NOW RX callback (true arrival). Nominal 20 ms; report mean + worst deviation per second. */
    int64_t  prev_voice_us = 0;
    uint32_t jit_n = 0;
    uint64_t jit_sum_iat = 0;
    int64_t  jit_maxdev = 0;

    for (;;) {
        /* ---- TX: mic -> AEC -> Opus -> seal -> frame -> broadcast ---- */
        int n = audio.capture(audio.ctx, mic, OMI_FRAME_SAMPLES);
        if (n == OMI_FRAME_SAMPLES && g_group_ok) {
            aec.process(aec.ctx, mic, ref, n);   /* passthrough until esp-sr AEC lands */
            int ob = omi_opus_encode(enc, mic, opus, OMI_VOICE_MAX_PAYLOAD - OMI_AEAD_TAG_BYTES);

            /* Number of synthetic voice streams this board emits this frame, and the base
             * originator UID they occupy. Normal build: 1 stream, this node's own UID. */
            int     nstreams = 1;
            uint8_t base_uid = g_self_uid;
#ifdef OMI_SYNTH_LOAD
            /* Multi-stream load sweep (no extra boards): each board fakes `nstreams` distinct
             * talkers to drive channel airtime + RX-queue depth toward the 6-8 node regime.
             * k ramps in lockstep off the shared disciplined clock (both boards agree on the
             * stage), so aggregate channel load = kA + kB is well-defined. Master and slave
             * take non-overlapping UID ranges to avoid dedup collisions. */
            bool clock_ok = g_is_master || omi_timesync_is_synced(&ts);
            if (clock_ok) {
                uint64_t disc = omi_timesync_now(&ts, (uint64_t)g_clock.now_us(g_clock.ctx));
                int stage = (int)(disc / (uint64_t)OMI_SYNTH_STAGE_US);
                nstreams = stage + 1;
                if (nstreams > OMI_SYNTH_KMAX) nstreams = OMI_SYNTH_KMAX;
            }
            base_uid = g_is_master ? 0x00 : 0x40;   /* disjoint synthetic ranges per board */
#endif
            if (ob > 0) {
                for (int i = 0; i < nstreams; i++) {
                    uint8_t uid = (uint8_t)(base_uid + i);   /* normal build: i=0 -> g_self_uid */
                    int sl = omi_crypto_seal(&g_group, uid, tx_seq, opus, (size_t)ob,
                                             sealed, sizeof(sealed));
                    if (sl <= 0) continue;
                    omi_voice_frame vf;
                    memset(&vf, 0, sizeof(vf));
                    vf.originator_id = uid;
                    vf.sequence_num  = tx_seq;
                    vf.ttl           = 1;
                    vf.payload_len   = (uint8_t)sl;
                    memcpy(vf.payload, sealed, (size_t)sl);
                    int w = omi_voice_frame_encode(&vf, wire, sizeof(wire));
                    if (w > 0 && radio.broadcast(radio.ctx, wire, (size_t)w) >= 0) {
                        st_tx++;
                    }
                }
            }
            tx_seq++;
        }

        /* ---- RX drain: beacon (timesync/election) vs voice (jitter + jitter buffer) ---- */
        int rn;
        while ((rn = radio.receive(radio.ctx, rx, sizeof(rx))) > 0) {
            int64_t rx_us = omi_esp32s3_radio_last_rx_us();   /* true arrival (RX callback) */

            if (rn == (int)OMI_BEACON_WIRE_LEN) {
                omi_beacon b;
                if (omi_beacon_decode(rx, (size_t)rn, &b) == 0) {
                    if (b.master_id < g_self_uid) {
                        g_is_master = false;                    /* lower UID present → stand down */
                    }
                    if (!g_is_master) {
                        omi_timesync_on_beacon(&ts, b.master_time_us, (uint64_t)rx_us);
                    }
                }
                continue;
            }

            omi_voice_frame rf;
            if (omi_voice_frame_decode(rx, (size_t)rn, &rf) != 0) {
                continue;
            }
            uint8_t plain[OMI_VOICE_MAX_PAYLOAD];
            int pl = omi_crypto_open(&g_group, rf.originator_id, rf.sequence_num,
                                     rf.payload, rf.payload_len, plain, sizeof(plain));
            if (pl >= 0 && omi_dedup_accept(&dedup, rf.originator_id, rf.sequence_num)) {
                st_rx_ok++;   /* true RX-good rate (pre-jitter): sags below sent rate on loss */
                if (omi_jitter_push(&jb, rf.sequence_num, plain, (uint8_t)pl)) {
                    pushes++;
                }
                /* soft-TDMA jitter: inter-arrival of accepted peer frames vs 20 ms nominal */
                if (prev_voice_us != 0) {
                    int64_t dev = (rx_us - prev_voice_us) - 20000;
                    if (dev < 0) dev = -dev;
                    jit_sum_iat += (uint64_t)(rx_us - prev_voice_us);
                    jit_n++;
                    if (dev > jit_maxdev) jit_maxdev = dev;
                }
                prev_voice_us = rx_us;
            }
        }

        /* ---- Playout: pop -> decode / conceal -> speaker (once primed) ---- */
        if (pushes >= START_DEPTH) {
            uint8_t pl[OMI_VOICE_MAX_PAYLOAD];
            uint8_t pll = 0;
            omi_jb_status s = omi_jitter_pop(&jb, pl, &pll);
            if (s == OMI_JB_OK) {
                if (omi_opus_decode(dec, pl, pll, out) == OMI_FRAME_SAMPLES) {
                    audio.playback(audio.ctx, out, OMI_FRAME_SAMPLES);
                    st_dec++;
                }
            } else if (s == OMI_JB_LOSS) {
                if (omi_opus_conceal(dec, out) == OMI_FRAME_SAMPLES) {
                    audio.playback(audio.ctx, out, OMI_FRAME_SAMPLES);
                    st_conceal++;
                }
            } else {
                memset(out, 0, sizeof(out));   /* underrun → silence, keep I2S TX clocked */
                audio.playback(audio.ctx, out, OMI_FRAME_SAMPLES);
            }
        }

        /* ---- 1 Hz bring-up stats (lets a headless bench confirm frames flow) ---- */
        int64_t now = esp_timer_get_time();
        if (now - st_t >= 1000000) {
            unsigned mean = jit_n ? (unsigned)(jit_sum_iat / jit_n) : 0;
            uint32_t drops_now = omi_esp32s3_radio_rx_drops();
            uint32_t drops = drops_now - drops_prev;   /* RX-queue overflow this second */
            drops_prev = drops_now;
            ESP_LOGI(TAG,
                     "load: txf=%u rxok=%u rxdrop=%u | voice rx=%u conceal=%u | %s off=%lldus | iat mean=%uus maxdev=%uus n=%u",
                     (unsigned)st_tx, (unsigned)st_rx_ok, (unsigned)drops,
                     (unsigned)st_dec, (unsigned)st_conceal,
                     omi_timesync_is_synced(&ts) ? "SYNC" : "unsync",
                     (long long)ts.offset_us, mean, (unsigned)jit_maxdev, (unsigned)jit_n);
            st_tx = st_dec = st_conceal = st_rx_ok = 0;
            jit_n = 0; jit_sum_iat = 0; jit_maxdev = 0;
            st_t = now;
        }
    }
}

/* Mesh coordination — beacon broadcast for peer presence. Core 0.
 * RX draining lives in audio_task (single owner of the radio RX queue); timesync/slots/self-heal
 * orchestration slots in here once the voice link is confirmed on hardware. */
static void mesh_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "mesh task up on core %d (beacon)", xPortGetCoreID());

    omi_radio_port radio = g_radio;
    omi_clock_port clk = g_clock;

    uint8_t wire[OMI_BEACON_WIRE_LEN];
    for (;;) {
        if (g_is_master) {
            omi_beacon b = {
                .master_id = g_self_uid,
                .epoch = 0,
                .master_time_us = clk.now_us(clk.ctx),
            };
            omi_beacon_encode(&b, wire, sizeof(wire));
            radio.broadcast(radio.ctx, wire, sizeof(wire));
        }
        vTaskDelay(pdMS_TO_TICKS(100));   /* 10 Hz beacon → faster timesync convergence */
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "open-mesh-intercom mesh-node boot (ESP32-S3)");

    esp_err_t nv = nvs_flash_init();
    if (nv == ESP_ERR_NVS_NO_FREE_PAGES || nv == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* Unconfigured → provisioning portal (never silently defaults a phrase). */
    if (!omi_prov_is_configured()) {
        ESP_LOGW(TAG, "unconfigured — starting SoftAP provisioning portal");
        omi_prov_start();  /* does not return: reboots when a phrase is saved */
    }

    char phrase[160];
    int plen = omi_prov_load_phrase(phrase, sizeof(phrase));
    ESP_LOGI(TAG, "configured: binding phrase loaded (%d chars)", plen);

    if (plen > 0 && omi_group_derive(phrase, (size_t)plen, &g_group) == 0) {
        g_group_ok = true;
        ESP_LOGI(TAG, "group derived: uid=0x%08X", (unsigned)g_group.uid);
    } else {
        ESP_LOGE(TAG, "group key derivation failed — voice path disabled");
    }

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    g_self_uid = mac[5];  /* provisional node id from MAC */

    omi_timesync ts;
    omi_timesync_init(&ts);
    ESP_LOGI(TAG, "core linked (timesync synced=%d)", (int)omi_timesync_is_synced(&ts));

    /* Bring up the platform ports here, sequentially, before either task runs — radio and audio
     * _start are one-shot and race if called from both tasks. */
    g_clock = omi_esp32s3_clock();
    g_radio = omi_esp32s3_radio();          /* Wi-Fi + ESP-NOW */
    g_audio = omi_esp32s3_audio();          /* I2S full-duplex */
    g_aec   = omi_esp32s3_echo_noise();     /* passthrough for now */
    ESP_LOGI(TAG, "ports up: clock now_us=%llu", (unsigned long long)g_clock.now_us(g_clock.ctx));

    /* Dual-core split: audio+voice on core 1 (Opus VAR_ARRAYS need ~64 KB), mesh on core 0. */
    xTaskCreatePinnedToCore(audio_task, "audio", 65536, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(mesh_task, "mesh", 4096, NULL, 5, NULL, 0);

    ESP_LOGI(TAG, "boot complete; tasks started");
}
