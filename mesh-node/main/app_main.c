/*
 * mesh-node entry point (ESP32-S3).
 *
 * Full-duplex voice over the mesh, wiring the platform ports to the portable core pipeline
 * validated on host (host/pipeline_demo.c):
 *
 *   TX (core 1): I2S capture -> AEC(passthrough) -> Opus encode -> AES-CCM seal -> voice frame
 *                -> ESP-NOW broadcast
 *   RX (core 1): ESP-NOW receive -> frame decode -> AES-CCM open -> dedup -> mixer (per-talker
 *                jitter buffer + decoder); playout ticks the mixer -> decode/PLC + sum -> I2S
 *   Mesh (core 0): beacon broadcast (peer presence; timesync/slots/self-heal wired later)
 *
 * Open-mic (no PTT) — correct until a speaker is wired and the echo loop appears; then esp-sr
 * AEC (currently a passthrough stub) replaces the stub to keep full-duplex from howling.
 * Many-to-many: the mixer keeps one jitter buffer + one Opus decoder per remote originator
 * (up to OMI_MIXER_MAX_TALKERS) and sums them each playout tick — the real 2-8 node path.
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
#include "esp_app_desc.h"

#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi/crypto.h"
#include "omi/beacon.h"
#include "omi/opus_codec.h"
#include "omi/voice_frame.h"
#include "omi/dedup.h"
#include "omi/mixer.h"          /* per-talker jitter buffer + decoder (wraps jitter_buffer.h) */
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
#define OMI_SYNTH_KMAX 7            /* k=1..7 then hold; a receiver sees 7 talkers = 8-node mesh
                                    * (matches OMI_MIXER_MAX_TALKERS: 1 encode + 7 decode + mix) */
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

/* Stage-B phone bridge: fold the consumer-link's decoded phone audio (S3 I2S1 slave RX) into the
 * mesh mix. Ducked under intercom voice by a smoothed gain — fast attack (~50 ms) when a talker
 * appears, slow release (~300 ms) when they stop — so nav/call audio drops under speech without
 * pumping; intercom voice itself never ducks. PRIO-gated: nothing is mixed unless the consumer-link
 * signals it is streaming. Called BEFORE the AEC-reference copy so the reference includes the phone
 * audio the speaker actually plays, and the AEC cancels phone echo too. */
#define DUCK_UNITY    32768   /* Q15 gain = 1.0 (phone at full level) */
#define DUCK_FLOOR     5800   /* ~-15 dB: phone under active intercom */
#define DUCK_ATTACK   10800   /* per-frame Q15 step DOWN toward FLOOR (~2.5 frames ≈ 50 ms) */
#define DUCK_RELEASE   1800   /* per-frame Q15 step UP toward UNITY  (~15 frames ≈ 300 ms) */

/* Bridge activity, sampled by the 1 Hz stats: frames with PRIO asserted, and real (non-padded)
 * samples pulled from I2S1 — the direct "phone audio is reaching the S3" signal. */
static uint32_t g_br_frames;
static uint32_t g_br_samples;
static int32_t  g_duck = DUCK_UNITY;   /* current phone duck gain (Q15), sampled by stats */

static void mix_phone_bridge(int16_t *out, bool voice_present)
{
    static int32_t duck = DUCK_UNITY;               /* smoothed duck gain, Q15, persists across frames */
    static int16_t phone[OMI_FRAME_SAMPLES];

    if (!omi_esp32s3_bridge_active()) {
        duck = DUCK_UNITY;                          /* phone not streaming → reset, mix nothing */
        g_duck = duck;
        return;
    }
    int have = omi_esp32s3_bridge_read(phone, OMI_FRAME_SAMPLES);   /* non-blocking, silence-padded */
    g_br_frames++;
    g_br_samples += (uint32_t)have;

    int32_t target = voice_present ? DUCK_FLOOR : DUCK_UNITY;
    if (duck > target)      { duck -= DUCK_ATTACK;  if (duck < target) duck = target; }
    else if (duck < target) { duck += DUCK_RELEASE; if (duck > target) duck = target; }
    g_duck = duck;

    for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
        int32_t s = (int32_t)out[i] + (((int32_t)phone[i] * duck) >> 15);
        out[i] = (int16_t)(s > 32767 ? 32767 : (s < -32768 ? -32768 : s));
    }
}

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
    omi_mixer *mixer = omi_mixer_create();   /* per-talker jitter buffer + decoder + mix */
    if (enc == NULL || mixer == NULL) {
        ESP_LOGE(TAG, "opus encoder / mixer init failed (out of memory?)");
        vTaskDelete(NULL);
        return;
    }

    omi_dedup dedup;
    omi_dedup_init(&dedup);

    /* Off-stack (single audio task) — leaves the 64 KB stack for Opus's deep VAR_ARRAYS. */
    static int16_t mic[OMI_FRAME_SAMPLES];
    static int16_t ref[OMI_FRAME_SAMPLES];   /* AEC reference = the frame last played to the speaker */
    static int16_t out[OMI_FRAME_SAMPLES];
    static uint8_t opus[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t sealed[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t wire[OMI_VOICE_MAX_WIRE];
    static uint8_t rx[256];

    uint32_t tx_seq = 0;

    uint32_t st_tx = 0, st_dec = 0, st_conceal = 0;
    uint32_t st_rx_ok = 0;                                 /* opened+deduped frames/s (true RX-good) */
    uint32_t drops_prev = omi_esp32s3_radio_rx_drops();    /* RX-queue overflow, per-second delta */
    int64_t  st_t = esp_timer_get_time();

    /* Decode+mix CPU load: time spent in omi_mixer_tick (1 encode + N decode + mix is the real
     * per-node cost at N+1 nodes). Report mean + worst per second against the 20 ms budget. */
    uint64_t mix_sum_us = 0;
    uint32_t mix_ticks = 0;
    int64_t  mix_max_us = 0;
    uint64_t aec_sum_us = 0;   /* AEC process() cost — real-time CPU budget probe */
    uint32_t aec_n = 0;

    for (;;) {
        /* ---- TX: mic -> AEC -> Opus -> seal -> frame -> broadcast ---- */
        int n = audio.capture(audio.ctx, mic, OMI_FRAME_SAMPLES);
        if (n == OMI_FRAME_SAMPLES && g_group_ok) {
            int64_t a0 = esp_timer_get_time();
            aec.process(aec.ctx, mic, ref, n);
            aec_sum_us += (uint64_t)(esp_timer_get_time() - a0);
            aec_n++;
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
                st_rx_ok++;   /* true RX-good rate (pre-mix): sags below sent rate on loss */
                /* Route to the originator's own jitter buffer + decoder (claims a talker slot
                 * on first sight). Full table → dropped-and-reported inside the mixer. */
                omi_mixer_push(mixer, rf.originator_id, rf.sequence_num, plain, (uint8_t)pl);
            }
        }

        /* ---- Playout: mix all active talkers -> one frame -> speaker ---- */
        {
            unsigned dn = 0, cn = 0;
            int64_t m0 = esp_timer_get_time();
            omi_mixer_tick(mixer, out, &dn, &cn);   /* silence when no talker → keeps I2S clocked */
            int64_t mdt = esp_timer_get_time() - m0;
            mix_phone_bridge(out, dn > 0);   /* Stage-B: fold in phone audio (ducked), before AEC ref */
            audio.playback(audio.ctx, out, OMI_FRAME_SAMPLES);
            memcpy(ref, out, sizeof(ref));   /* this playout is next frame's AEC reference (incl. phone) */
            st_dec += dn;
            st_conceal += cn;
            mix_sum_us += (uint64_t)mdt;
            mix_ticks++;
            if (mdt > mix_max_us) mix_max_us = mdt;
        }

        /* ---- 1 Hz bring-up stats (lets a headless bench confirm frames flow) ---- */
        int64_t now = esp_timer_get_time();
        if (now - st_t >= 1000000) {
            uint32_t drops_now = omi_esp32s3_radio_rx_drops();
            uint32_t drops = drops_now - drops_prev;   /* RX-queue overflow this second */
            drops_prev = drops_now;
            unsigned mix_mean = mix_ticks ? (unsigned)(mix_sum_us / mix_ticks) : 0;
            unsigned aec_mean = aec_n ? (unsigned)(aec_sum_us / aec_n) : 0;
            ESP_LOGI(TAG,
                     "load: txf=%u rxok=%u rxdrop=%u | aec_us=%u mix tick_us=%u/%u | talk=%d dec=%u con=%u | phone=%s br_f=%u br_smp=%u duck=%d%% | %s off=%lldus",
                     (unsigned)st_tx, (unsigned)st_rx_ok, (unsigned)drops,
                     aec_mean, mix_mean, (unsigned)mix_max_us,
                     omi_mixer_active(mixer), (unsigned)st_dec, (unsigned)st_conceal,
                     omi_esp32s3_bridge_active() ? "STREAM" : "idle",
                     (unsigned)g_br_frames, (unsigned)g_br_samples, (int)(g_duck * 100 / DUCK_UNITY),
                     omi_timesync_is_synced(&ts) ? "SYNC" : "unsync",
                     (long long)ts.offset_us);
            st_tx = st_dec = st_conceal = st_rx_ok = 0;
            mix_sum_us = 0; mix_ticks = 0; mix_max_us = 0;
            aec_sum_us = 0; aec_n = 0;
            g_br_frames = 0; g_br_samples = 0;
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
    /* Boot banner — identifies the board + firmware over USB serial (two boards, two ports). */
    const esp_app_desc_t *desc = esp_app_get_description();
    printf("\n########## voxroam · mesh-node (intercom) ##########\n");
    printf("board:  %s    target: %s\n", omi_esp32s3_board_name(), CONFIG_IDF_TARGET);
    printf("fw:     %s    built %s %s\n", desc->version, desc->date, desc->time);
    printf("####################################################\n\n");

#ifdef AEC_TEST
    /* Build with -DAEC_TEST=1: run the esp-sr AEC/ERLE bench instead of the mesh (no radio/audio,
     * no speaker). Does not return. */
    extern void aec_test_run(void);
    aec_test_run();
#endif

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
    omi_esp32s3_bridge_start();             /* Stage-B: I2S1 slave RX from the consumer-link (phone audio) */
    ESP_LOGI(TAG, "ports up: clock now_us=%llu", (unsigned long long)g_clock.now_us(g_clock.ctx));

    /* Dual-core split: audio+voice on core 1 (Opus VAR_ARRAYS need ~64 KB), mesh on core 0. */
    xTaskCreatePinnedToCore(audio_task, "audio", 65536, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(mesh_task, "mesh", 4096, NULL, 5, NULL, 0);

    ESP_LOGI(TAG, "boot complete; tasks started");
}
