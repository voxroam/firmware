/*
 * mesh-node entry point (ESP32-S3).
 *
 * Full-duplex voice over the mesh, wiring the platform ports to the portable core pipeline
 * validated on host (host/pipeline_demo.c):
 *
 *   TX (core 1): I2S capture -> AEC -> Opus encode -> AES-CCM seal -> voice frame
 *                -> ESP-NOW broadcast
 *   RX (core 1): ESP-NOW receive -> frame decode -> AES-CCM open -> dedup -> mixer (per-talker
 *                jitter buffer + decoder); playout ticks the mixer -> decode/PLC + sum -> I2S
 *   Mesh (core 0): beacon broadcast (peer presence; timesync/slots/self-heal wired later)
 *
 * Open-mic (no PTT), so the echo loop is open and the AEC is load-bearing: the echo/noise port
 * is the real esp-sr canceller by default (-DOMI_AEC=espsr). If it fails to init, TX is GATED
 * rather than passing un-cancelled mic audio — feedback in the rider's ears is worse than a
 * silent transmitter, and a serial log is invisible inside a helmet. -DOMI_AEC=none selects no
 * canceller at all: a declared choice for PTT/half-duplex or separated transducers, not a
 * fallback. See mesh-node/CMakeLists.txt and ../../LICENSE-EXCEPTION.txt.
 * Many-to-many: the mixer keeps one jitter buffer + one Opus decoder per remote originator
 * (up to OMI_MIXER_MAX_TALKERS) and sums them each playout tick — the real 2-8 node path.
 */
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"

#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi/crypto.h"
#include "omi/beacon.h"
#include "omi/opus_codec.h"
#include "omi/voice_frame.h"
#include "omi/dedup.h"
#include "omi/mixer.h"          /* per-talker jitter buffer + decoder (wraps jitter_buffer.h) */
#include "omi/link_stats.h"     /* per-talker LQ + RSSI (ELRS-style debug instrumentation) */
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
static bool      g_aec_ok;    /* false = AEC required but not running -> TX gated (see boot) */
static uint8_t   g_self_uid;
static uint16_t  g_session;   /* random per boot — stamped on every voice frame we send. Lets
                               * receivers tell "this node rebooted, its seq restarted" from
                               * "these are stale/replayed frames", and keeps the AEAD nonce
                               * unique across boots. See omi/voice_frame.h. */

/* Master election: start as master; stand down when a lower-UID beacon is heard (audio_task RX).
 * mesh_task beacons only while master. Simple bool — a one-cycle race on stand-down is benign. */
static volatile bool g_is_master = true;

/* Stats handoff — the audio task must NEVER touch the UART.
 * ESP_LOG writes the console synchronously: ~300 bytes at 115200 baud blocks the CALLING task for
 * ~26 ms, longer than the whole 20 ms frame. Printed from the audio task that starved the I2S TX
 * DMA, and a starved DMA repeats its last buffer — an audible click, once per log line
 * (docs/aec.md → The missing term). So the audio task only snprintf()s into these buffers (no
 * I/O, ~100 us) and mesh_task on core 0 pays the UART cost.
 * Handoff protocol: the audio task fills only when g_stat_n == 0, publishes by setting it, and
 * the printer clears it. Single writer each way, one word — no lock needed. */
#define OMI_STAT_LINES 3
#define OMI_STAT_LEN   200
static char g_stat[OMI_STAT_LINES][OMI_STAT_LEN];
static volatile int g_stat_n;

/* ---- AEC pipeline: the canceller runs on core 0, not on the audio core ----
 * The esp-sr AEC costs ~7.7 ms of the 20 ms frame (docs/aec.md). Inline on core 1 it left ~2 ms
 * of slack at ONE talker, and the corrected budget says 7 talkers (the 8-node design target)
 * needs ~25 ms — i.e. it does not fit. Moving it off the audio core is the documented scaling fix.
 *
 * It has to be PIPELINED to buy anything: the audio task hands frame N to aec_task and encodes
 * frame N-1's cleaned mic. If it blocked on the result instead, core 1 would idle for exactly as
 * long as core 0 worked and the loop's wall time would be unchanged.
 *
 * COST: one frame (~20 ms) of extra TX latency. That is a real regression on a conversational-
 * latency product and is the price of the headroom — state it, do not bury it.
 *
 * The AEC reference was already the PREVIOUS playout (`memcpy(ref, out)` at the end of the loop),
 * so pipelining does not add reference skew — the aec_task receives the same (mic_N, ref_N-1)
 * pairing the inline version used. Alignment is unchanged, which matters: esp-sr runs
 * filter_length=2 and a jittery reference would cost ERLE.
 *
 * Queues are depth 2 and non-blocking in both directions: the audio task must never wait on the
 * canceller. A full queue drops the frame and is COUNTED (aecdrop), never silently absorbed. */
typedef struct {
    int16_t mic[OMI_FRAME_SAMPLES];
    int16_t ref[OMI_FRAME_SAMPLES];
} omi_aec_job;

static QueueHandle_t g_aec_in;    /* audio -> aec: (mic, ref) */
static QueueHandle_t g_aec_out;   /* aec -> audio: cleaned mic */
static volatile uint32_t g_aec_drop;   /* frames the pipeline could not accept/return */
static volatile uint32_t g_aec_us;     /* last aec_process() duration — now measured on core 0 */

/* aec_task is defined after the port globals it reads — see below. */

/* Platform ports — initialized ONCE in app_main (single-threaded). The _start routines behind
 * these are not safe to call concurrently from both tasks (racing esp_wifi_init aborts). */
static omi_radio_port      g_radio;
static omi_audio_port      g_audio;
static omi_echo_noise_port g_aec;
static omi_clock_port      g_clock;

/* The canceller, on core 0. See the AEC pipeline comment above for why it is pipelined and what
 * that costs. Owns g_aec; the audio task no longer touches it. */
static void aec_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "aec task up on core %d (canceller off the audio core)", xPortGetCoreID());
    omi_echo_noise_port aec = g_aec;
    static omi_aec_job job;   /* 1.3 KB — off-stack */
    for (;;) {
        if (xQueueReceive(g_aec_in, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        aec.process(aec.ctx, job.mic, job.ref, OMI_FRAME_SAMPLES);
        g_aec_us = (uint32_t)(esp_timer_get_time() - t0);
        if (xQueueSend(g_aec_out, job.mic, 0) != pdTRUE) {
            g_aec_drop++;   /* audio task hasn't drained — report, don't stall the canceller */
        }
    }
}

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

/* Speaker output stage: drive gain -> soft limiter. The bridge/phone source runs hot (~-6 dBFS)
 * and the MAX98357A adds ~9 dB. A flat gain clips the speaker at ~-18 dB (loud content) so the safe
 * flat level was -20 dB; the limiter instead drives louder (better over road noise) and only shaves
 * the peaks, hard-capping at the amp-clean ceiling found on the bench. Tune GAIN up for loudness,
 * KNEE/CEIL to the amp's clean-output limit. 32768 = 0 dB. */
#define OMI_SPK_GAIN_Q15  5800   /* ~-15 dB drive into the limiter (louder average than the -20 dB flat) */
#define OMI_LIM_KNEE      1500   /* ~-27 dBFS: soft-knee onset (4:1 compression above) */
#define OMI_LIM_CEIL      2200   /* ~-23.5 dBFS: hard ceiling at the amp/5V SUSTAINED-power limit (dense
                                  * content sags the rail before peak-clipping). Raising it needs a stiffer
                                  * 5V supply / bulk cap, not firmware. */

/* ---- Voice-activity gate for ducking ----
 * "A frame decoded this tick" (dn > 0) is NOT voice activity in an OPEN-MIC mesh, and using it
 * as one was a real bug: peers transmit 50 fps unconditionally, silence included, so dn > 0 is
 * true forever. Measured 2026-07-15 with phone audio + one peer powered: duck sat pinned at the
 * 17% floor for 70 s straight, dec=40-51 throughout, and NEVER returned to 100%. Effect: phone
 * audio was attenuated ~15 dB permanently whenever any node was switched on — plus audible
 * pumping, as the few empty ticks per second started a 300 ms release that the next frame slammed
 * shut. dn > 0 answers "did a packet arrive?"; ducking needs "is someone talking?". Those are the
 * same question only in a PTT system, which this deliberately is not.
 *
 * So gate on decoded ENERGY. Thresholds are measured, not guessed (tools MESH_CAP captures of
 * the mixer output, which at this point in the loop is voice-only — phone audio is mixed in
 * after): remote room ambient ~200 RMS (~-44 dBFS), real speech ~2600-7400 RMS (~-22..-13 dBFS).
 * A wide gap; ~800 RMS (~-32 dBFS) sits clear of both.
 *
 * HONEST LIMIT: an energy gate ducks for anything loud — wind, a cough, a helmet knock. The
 * correct design signals voice activity at the SOURCE (the talker's own VAD, carried in the
 * frame), which also stops transmitting silence and saves airtime. That is a wire-format change
 * and is not built; see firmware/README.md. */
#define VAD_ON_MS2   (800L * 800L)   /* mean-square on-threshold  (~-32 dBFS) */
#define VAD_OFF_MS2  (500L * 500L)   /* off-threshold: hysteresis, so it cannot chatter */
#define VAD_HANG     15              /* ~300 ms: hold through inter-word gaps, not just syllables */

/* True while remote speech is present. Mean-square, so no sqrt in the real-time path. */
static bool voice_active(const int16_t *pcm, int n)
{
    static bool on;
    static int  hang;
    int64_t acc = 0;
    for (int i = 0; i < n; i++) {
        acc += (int32_t)pcm[i] * (int32_t)pcm[i];
    }
    int64_t ms = acc / n;
    if (ms > VAD_ON_MS2) {
        on = true;
        hang = VAD_HANG;
    } else if (on && ms < VAD_OFF_MS2) {
        if (--hang <= 0) {
            on = false;
        }
    }
    return on;
}

/* Bridge activity, sampled by the 1 Hz stats: frames with PRIO asserted, and real (non-padded)
 * samples pulled from I2S1 — the direct "phone audio is reaching the S3" signal. */
static uint32_t g_br_frames;
static uint32_t g_br_samples;
static int32_t  g_duck = DUCK_UNITY;   /* current phone duck gain (Q15), sampled by stats */

#ifdef BRIDGE_STREAM
/* G.711 µ-law encode (matches tools/voicelink-demo, decoded by tools/record-wav.py). */
static uint8_t omi_linear2ulaw(int16_t pcm)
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
#endif

/* Soft peak limiter: unity below the knee, 4:1 compression above it toward a hard ceiling set at the
 * amp's clean-output limit. Lets the drive gain run hot for loudness without the transient peaks
 * clipping the speaker (voice/nav tolerate the compression fine). */
static inline int16_t omi_soft_limit(int32_t v)
{
    int32_t a = v < 0 ? -v : v;
    if (a > OMI_LIM_KNEE) {
        a = OMI_LIM_KNEE + ((a - OMI_LIM_KNEE) >> 2);
        if (a > OMI_LIM_CEIL) a = OMI_LIM_CEIL;
    }
    return (int16_t)(v < 0 ? -a : a);
}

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

#ifdef MESH_CAP
/* Mesh playout capture (build with -DMESH_CAP=1): the normal pipeline runs untouched; once the
 * first decoded voice frame appears, record MESH_CAP_SECONDS of BOTH the raw mixer output
 * (pre-gain) and the final post-limiter playout (exactly what I2S gets) into PSRAM, then silence
 * the logger and base64-dump both buffers forever (TONE_CAP/BRIDGE_CAP wire format, one OMICAP
 * block per buffer, name= tag distinguishes them). Localizes crackle: concealment gaps appear in
 * BOTH buffers; a limiter artifact appears only in playout; a clean pair with a crackling
 * speaker means the fault is analog, after the DAC. */
#define MESH_CAP_SECONDS 10
#define MESH_CAP_SAMPLES (MESH_CAP_SECONDS * OMI_SAMPLE_RATE_HZ)

static int16_t *s_cap_premix;
static int16_t *s_cap_playout;
static int      s_cap_got;      /* samples captured so far; -1 = not yet triggered */

static void mesh_cap_dump(const char *name, const int16_t *pcm, int nsamples)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *raw = (const uint8_t *)pcm;
    const int nbytes = nsamples * 2;
    printf("\nOMICAP-BEGIN rate=%d samples=%d name=%s\n", OMI_SAMPLE_RATE_HZ, nsamples, name);
    int col = 0;
    for (int i = 0; i < nbytes; i += 3) {
        uint32_t w = (uint32_t)raw[i] << 16;
        if (i + 1 < nbytes) w |= (uint32_t)raw[i+1] << 8;
        if (i + 2 < nbytes) w |= raw[i+2];
        char o[4];
        o[0] = b64[(w >> 18) & 0x3F];
        o[1] = b64[(w >> 12) & 0x3F];
        o[2] = (i + 1 < nbytes) ? b64[(w >> 6) & 0x3F] : '=';
        o[3] = (i + 2 < nbytes) ? b64[w & 0x3F] : '=';
        fwrite(o, 1, 4, stdout);
        if ((col += 4) >= 76) { putchar('\n'); col = 0; }
    }
    printf("\nOMICAP-END\n");
    fflush(stdout);
}
#endif

/* Audio path — full-duplex voice over the mesh, plus RX drain + playout. Core 1.
 * Owns the codec, dedup, and jitter buffer (single task → no locking). */
static void audio_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "audio task up on core %d (full-duplex voice over mesh)", xPortGetCoreID());

    omi_audio_port      audio = g_audio;
    omi_radio_port      radio = g_radio;   /* the AEC port is owned by aec_task on core 0 */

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

    /* Per-talker link quality + RSSI, fed on dedup-accepted voice frames only — beacons carry
     * no sequence number, so a TX-gated peer (e.g. failed AEC) shows NO links line even while
     * its beacons arrive: absence here means "no voice reaching us", by design. */
    static omi_link_stats links;
    omi_link_stats_init(&links);

    /* Off-stack (single audio task) — leaves the 64 KB stack for Opus's deep VAR_ARRAYS. */
    static int16_t mic[OMI_FRAME_SAMPLES];
    static int16_t ref[OMI_FRAME_SAMPLES];   /* AEC reference = the frame last played to the speaker */
    static int16_t out[OMI_FRAME_SAMPLES];
    static uint8_t opus[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t sealed[OMI_VOICE_MAX_PAYLOAD];
    static uint8_t wire[OMI_VOICE_MAX_WIRE];
    static uint8_t rx[256];

    uint32_t tx_seq = 0;

#ifdef MESH_CAP
    s_cap_premix  = heap_caps_malloc(MESH_CAP_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_cap_playout = heap_caps_malloc(MESH_CAP_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_cap_got = -1;
    if (s_cap_premix == NULL || s_cap_playout == NULL) {
        ESP_LOGE(TAG, "MESH_CAP: PSRAM alloc of 2x %d samples failed", MESH_CAP_SAMPLES);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGW(TAG, "MESH_CAP armed: waiting for decoded voice, then capturing %d s", MESH_CAP_SECONDS);
#endif

    uint32_t st_tx = 0, st_dec = 0, st_conceal = 0;
    uint32_t st_rx_ok = 0;                                 /* opened+deduped frames/s (true RX-good) */
    /* Why is txf ~47 and not 50? Three candidates, indistinguishable until now — the loop runs
     * slow (loops<50), esp_now_send rejects frames (txfail>0), or the mic DMA overflows and audio
     * is dropped before we ever see it (ovf>0). Each implies a different bug; measure, don't guess. */
    uint32_t st_loops = 0, st_txfail = 0;
    uint32_t ovf_prev = omi_esp32s3_audio_rx_ovf();
    int64_t  loop_max_us = 0, loop_prev_us = esp_timer_get_time();
    /* Worst case per phase, per window. The stall is ~18 ms and lands in exactly one of these;
     * a max (not a mean) is what finds it, because a mean of 47 good frames hides one bad one. */
    int64_t  ph_cap = 0, ph_enc = 0, ph_tx = 0, ph_rx = 0, ph_play = 0;
    #define PHASE(var, expr) do { int64_t _t0 = esp_timer_get_time(); expr; \
                                  int64_t _d = esp_timer_get_time() - _t0; \
                                  if (_d > (var)) (var) = _d; } while (0)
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
        /* Loop period, measured at the top: capture() blocks on the mic, so a healthy loop ticks
         * at exactly the 20 ms frame cadence. A tail above 20 ms means the loop is over budget and
         * the DMA is overflowing behind us. */
        {
            int64_t now_us = esp_timer_get_time();
            int64_t dt = now_us - loop_prev_us;
            loop_prev_us = now_us;
            if (dt > loop_max_us) loop_max_us = dt;
            st_loops++;
        }

        /* ---- TX: mic -> [AEC on core 0] -> Opus -> seal -> frame -> broadcast ----
         * Hand this frame to the canceller and encode the PREVIOUS one it has finished. Both
         * queue ops are non-blocking: a stalled canceller must never stall the audio deadline. */
        int n;
        PHASE(ph_cap, n = audio.capture(audio.ctx, mic, OMI_FRAME_SAMPLES));
        if (n == OMI_FRAME_SAMPLES && g_group_ok && g_aec_ok) {
            int64_t a0 = esp_timer_get_time();
            {
                static omi_aec_job job;   /* off-stack: 1.3 KB */
                memcpy(job.mic, mic, sizeof(job.mic));
                memcpy(job.ref, ref, sizeof(job.ref));
                if (xQueueSend(g_aec_in, &job, 0) != pdTRUE) {
                    g_aec_drop++;   /* canceller behind → this mic frame is not transmitted */
                }
            }
            /* Cleaned frame N-1, if the canceller has produced one yet (empty while the pipeline
             * fills on the first frame). `mic` is reused as the cleaned buffer from here on. */
            bool have_clean = (xQueueReceive(g_aec_out, mic, 0) == pdTRUE);
            aec_sum_us += (uint64_t)(esp_timer_get_time() - a0);   /* handoff cost, NOT AEC cost */
            aec_n++;
            int ob = 0;
            if (have_clean) {
                PHASE(ph_enc, ob = omi_opus_encode(enc, mic, opus, OMI_VOICE_MAX_PAYLOAD - OMI_AEAD_TAG_BYTES));
            }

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
            int64_t _tx0 = esp_timer_get_time();
            if (ob > 0) {
                for (int i = 0; i < nstreams; i++) {
                    uint8_t uid = (uint8_t)(base_uid + i);   /* normal build: i=0 -> g_self_uid */
                    int sl = omi_crypto_seal(&g_group, uid, g_session, tx_seq, opus, (size_t)ob,
                                             sealed, sizeof(sealed));
                    if (sl <= 0) continue;
                    omi_voice_frame vf;
                    memset(&vf, 0, sizeof(vf));
                    vf.originator_id = uid;
                    vf.sequence_num  = tx_seq;
                    vf.session       = g_session;
                    vf.ttl           = 1;
                    vf.payload_len   = (uint8_t)sl;
                    memcpy(vf.payload, sealed, (size_t)sl);
                    int w = omi_voice_frame_encode(&vf, wire, sizeof(wire));
                    if (w > 0 && radio.broadcast(radio.ctx, wire, (size_t)w) >= 0) {
                        st_tx++;
                    } else {
                        st_txfail++;   /* seq still advances → the receiver sees a gap and conceals */
                    }
                }
            }
            { int64_t _d = esp_timer_get_time() - _tx0; if (_d > ph_tx) ph_tx = _d; }
            tx_seq++;
        }

        /* ---- RX drain: beacon (timesync/election) vs voice (jitter + jitter buffer) ---- */
        int64_t _rx0 = esp_timer_get_time();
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
            int pl = omi_crypto_open(&g_group, rf.originator_id, rf.session, rf.sequence_num,
                                     rf.payload, rf.payload_len, plain, sizeof(plain));
            if (pl >= 0 && omi_dedup_accept(&dedup, rf.originator_id, rf.session, rf.sequence_num)) {
                st_rx_ok++;   /* true RX-good rate (pre-mix): sags below sent rate on loss */
                omi_link_stats_on_frame(&links, rf.originator_id, rf.session, rf.sequence_num,
                                        omi_esp32s3_radio_last_rx_rssi(), (uint64_t)rx_us);
                /* Route to the originator's own jitter buffer + decoder (claims a talker slot
                 * on first sight; a new session re-primes it). Full table → dropped-and-reported
                 * inside the mixer. */
                omi_mixer_push(mixer, rf.originator_id, rf.session, rf.sequence_num,
                               plain, (uint8_t)pl);
            }
        }

        { int64_t _d = esp_timer_get_time() - _rx0; if (_d > ph_rx) ph_rx = _d; }

        /* ---- Playout: mix all active talkers -> one frame -> speaker ---- */
        {
            unsigned dn = 0, cn = 0;
            int64_t m0 = esp_timer_get_time();
            omi_mixer_tick(mixer, out, &dn, &cn);   /* silence when no talker → keeps I2S clocked */
            int64_t mdt = esp_timer_get_time() - m0;
            /* Stage-B: fold in phone audio (ducked), before the AEC ref copy. Gate on measured
             * voice ENERGY, not on dn>0 — see voice_active(): open-mic peers stream continuously,
             * so dn>0 never releases the duck. */
            mix_phone_bridge(out, voice_active(out, OMI_FRAME_SAMPLES));
#ifdef MESH_CAP
            /* Deterministic trigger: capture starts 5 s after boot, full stop. Energy triggers
             * (single-frame, then 100 ms sustained) both false-fired on ambient through the
             * currently-weak remote mic — with voice barely above room tone no threshold
             * separates them. Bench protocol instead: reset the board, talk from t=5 s to 15 s. */
            if (s_cap_got < 0 && dn > 0 && esp_timer_get_time() > 5000000) {
                s_cap_got = 0;
                ESP_LOGW(TAG, "MESH_CAP: t+5s — capture started, speak now");
            }
            if (s_cap_got >= 0 && s_cap_got < MESH_CAP_SAMPLES) {
                memcpy(&s_cap_premix[s_cap_got], out, sizeof(out));   /* pre-gain mixer output */
            }
#endif
            for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
                int32_t s = ((int32_t)out[i] * OMI_SPK_GAIN_Q15) >> 15;   /* drive gain */
                out[i] = omi_soft_limit(s);                               /* then limit peaks */
            }
#ifdef MESH_CAP
            if (s_cap_got >= 0 && s_cap_got < MESH_CAP_SAMPLES) {
                memcpy(&s_cap_playout[s_cap_got], out, sizeof(out));  /* post-limiter = what I2S gets */
                s_cap_got += OMI_FRAME_SAMPLES;
                if (s_cap_got >= MESH_CAP_SAMPLES) {
                    ESP_LOGW(TAG, "MESH_CAP: capture full, dumping (mesh voice stops now)");
                    esp_log_level_set("*", ESP_LOG_NONE);   /* nothing may interleave the base64 */
                    for (;;) {
                        mesh_cap_dump("premix",  s_cap_premix,  MESH_CAP_SAMPLES);
                        mesh_cap_dump("playout", s_cap_playout, MESH_CAP_SAMPLES);
                        vTaskDelay(pdMS_TO_TICKS(3000));
                    }
                }
            }
#endif
            PHASE(ph_play, audio.playback(audio.ctx, out, OMI_FRAME_SAMPLES));
            memcpy(ref, out, sizeof(ref));   /* this playout is next frame's AEC reference (incl. phone) */
            st_dec += dn;
            st_conceal += cn;
            mix_sum_us += (uint64_t)mdt;
            mix_ticks++;
            if (mdt > mix_max_us) mix_max_us = mdt;
        }

        /* ---- 1 Hz bring-up stats. FORMAT here (cheap), PRINT on core 0 (see g_stat) ---- */
        int64_t now = esp_timer_get_time();
        if (now - st_t >= 1000000) {
            uint32_t drops_now = omi_esp32s3_radio_rx_drops();
            uint32_t drops = drops_now - drops_prev;   /* RX-queue overflow this second */
            drops_prev = drops_now;
            unsigned mix_mean = mix_ticks ? (unsigned)(mix_sum_us / mix_ticks) : 0;
            unsigned hand_mean = aec_n ? (unsigned)(aec_sum_us / aec_n) : 0;   /* queue handoff */
            uint32_t ovf_now = omi_esp32s3_audio_rx_ovf();
            uint32_t ovf = ovf_now - ovf_prev;   /* mic chunks the DMA discarded this second */
            ovf_prev = ovf_now;
            /* Skip a report rather than stall the audio task waiting for the printer to drain —
             * a dropped diagnostic line is free, a missed frame deadline is a click. */
            if (g_stat_n == 0) {
                int k = 0;
                snprintf(g_stat[k++], OMI_STAT_LEN,
                         "diag: loops=%u loop_max=%lldus | txfail=%u ovf=%u aecdrop=%u | WORST-US cap=%lld enc=%lld tx=%lld rx=%lld play=%lld",
                         (unsigned)st_loops, (long long)loop_max_us, (unsigned)st_txfail, (unsigned)ovf,
                         (unsigned)g_aec_drop,
                         (long long)ph_cap, (long long)ph_enc, (long long)ph_tx,
                         (long long)ph_rx, (long long)ph_play);
                snprintf(g_stat[k++], OMI_STAT_LEN,
                         "load: txf=%u rxok=%u rxdrop=%u | aec_us=%u(core0) hand_us=%u mix tick_us=%u/%u | talk=%d dec=%u con=%u | phone=%s br_f=%u br_smp=%u duck=%d%% | %s off=%lldus",
                         (unsigned)st_tx, (unsigned)st_rx_ok, (unsigned)drops,
                         (unsigned)g_aec_us, hand_mean, mix_mean, (unsigned)mix_max_us,
                         omi_mixer_active(mixer), (unsigned)st_dec, (unsigned)st_conceal,
                         omi_esp32s3_bridge_active() ? "STREAM" : "idle",
                         (unsigned)g_br_frames, (unsigned)g_br_samples, (int)(g_duck * 100 / DUCK_UNITY),
                         omi_timesync_is_synced(&ts) ? "SYNC" : "unsync",
                         (long long)ts.offset_us);
                /* Per-talker link line (ELRS-style LQ% + RSSI dBm), only while voice is arriving —
                 * active window 2 s matches the LQ window, so a vanished peer drops off after 2 s. */
                omi_link_report lr[OMI_LINK_MAX_TALKERS];
                int ln = omi_link_stats_report(&links, (uint64_t)now, 2000000, lr, OMI_LINK_MAX_TALKERS);
                if (ln > 0) {
                    char lbuf[160];
                    int off = 0;
                    for (int i = 0; i < ln && off < (int)sizeof(lbuf) - 40; i++) {
                        off += snprintf(&lbuf[off], sizeof(lbuf) - (size_t)off,
                                        "%suid=%02X lq=%d%% rssi=%d dBm (avg %d)",
                                        i ? " | " : "",
                                        lr[i].originator, lr[i].lq_pct,
                                        lr[i].rssi_last, lr[i].rssi_avg);
                    }
                    snprintf(g_stat[k++], OMI_STAT_LEN, "links: %s", lbuf);
                }
                g_stat_n = k;   /* publish */
            }
            st_loops = 0; st_txfail = 0; loop_max_us = 0;
            ph_cap = ph_enc = ph_tx = ph_rx = ph_play = 0;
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

        /* Print the audio task's stats HERE, on core 0 — the synchronous UART write costs ~26 ms
         * and would blow the 20 ms frame deadline on the audio core (see g_stat). It only delays
         * the next beacon, which is harmless: master_time_us is stamped at send, so a late beacon
         * carries a late-but-correct timestamp rather than a wrong one. */
        int n = g_stat_n;
        if (n > 0) {
            for (int i = 0; i < n && i < OMI_STAT_LINES; i++) {
                ESP_LOGI(TAG, "%s", g_stat[i]);
            }
            g_stat_n = 0;   /* release the buffers back to the audio task */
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
    /* State the encoder setting: an A/B must never depend on remembering which unit was flashed
     * with what (2026-07-15: one was invalidated exactly that way). Override -DOPUS_COMPLEXITY=N. */
    printf("opus:   complexity=%d\n", omi_opus_encoder_complexity());
    printf("####################################################\n\n");

#ifdef AEC_TEST
    /* Build with -DAEC_TEST=1: run the esp-sr AEC/ERLE bench instead of the mesh (no radio/audio,
     * no speaker). Does not return. */
    extern void aec_test_run(void);
    aec_test_run();
#endif

#ifdef TONE_TEST
    /* Build with -DTONE_TEST=1: bring up ONLY the I2S output and play an alternating two-tone
     * signal out the speaker forever. Proves the DOUT->amp->speaker path + the shared BCLK/WS
     * output — no radio, group, crypto, or mic involved. A single lone board can't otherwise make
     * sound (playout sources only received frames). Build the product firmware with -DTONE_TEST=0. */
    {
        omi_audio_port a = omi_esp32s3_audio();   /* configures I2S + enables the amp (AMP_SD high) */
        static int16_t buf[OMI_FRAME_SAMPLES];
        const float twopi = 6.28318531f;
        /* Frequency sweep at a fixed moderate level (~-18 dBFS). If distortion tracks specific
         * frequencies (and not the level), it's the speaker resonating/rattling or its mounting —
         * mechanical, not the electrical/I2S path. Each step ~1.5 s (75 frames), logged so you can
         * name the offending band by ear against the console. */
        const float hzs[] = { 200.0f, 300.0f, 500.0f, 800.0f, 1000.0f, 1500.0f, 2000.0f, 3000.0f };
        const int   nhz   = sizeof(hzs) / sizeof(hzs[0]);
        const float amp   = 4000.0f;   /* ~-18 dBFS: moderate, below clipping */
        float ph = 0.0f;
        int frame = 0, step = -1;
        ESP_LOGI(TAG, "TONE_TEST: frequency sweep 200 Hz -> 3 kHz at amp=%.0f, ~1.5 s/step", (double)amp);
        for (;;) {
            int s = (frame / 75) % nhz;
            if (s != step) { step = s; ESP_LOGI(TAG, "  f=%.0f Hz", (double)hzs[s]); }
            float dph = twopi * hzs[s] / (float)OMI_SAMPLE_RATE_HZ;
            for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
                buf[i] = (int16_t)(amp * sinf(ph));
                ph += dph; if (ph > twopi) ph -= twopi;
            }
            a.playback(a.ctx, buf, OMI_FRAME_SAMPLES);
            frame++;
        }
    }
#endif

#ifdef TONE_CAP
    /* Build with -DTONE_CAP=1: objective speaker measurement. Play a stepped 200 Hz->3 kHz sweep
     * out the speaker while capturing this board's OWN mic (full-duplex) into PSRAM at native
     * 16 kHz/16-bit, then dump the recording as base64 over serial (the 115200 link can't stream
     * 256 kbit/s live, so we buffer then dump slowly). Host decodes to WAV and FFTs per tone to get
     * real THD vs frequency — tells us if the 2-3 kHz distortion is acoustic or imagined. The
     * speaker->air->mic capture is also the AEC acoustic-loopback rig. Build product with -DTONE_CAP=0. */
    {
        omi_audio_port a = omi_esp32s3_audio();
        const float twopi = 6.28318531f;
        const float hzs[] = { 200.0f, 300.0f, 500.0f, 800.0f, 1000.0f, 1500.0f, 2000.0f, 3000.0f };
        const int   nhz   = sizeof(hzs) / sizeof(hzs[0]);
        const float amp   = 4000.0f;
        const int   frames_per = 40;                      /* 40 * 20 ms = 0.8 s per tone */
        const int   total_fr  = nhz * frames_per;
        const int   NS = total_fr * OMI_FRAME_SAMPLES;    /* ~102 k samples ≈ 205 KB */
        int16_t *cap = heap_caps_malloc((size_t)NS * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        int16_t  buf[OMI_FRAME_SAMPLES];
        if (cap == NULL) { ESP_LOGE(TAG, "TONE_CAP: PSRAM alloc of %d samples failed", NS); for(;;) vTaskDelay(1000); }
        ESP_LOGI(TAG, "TONE_CAP: sweep+capture %d frames (%.1f s) into PSRAM, then base64 dump", total_fr, NS / 16000.0);
        float ph = 0.0f;
        for (int fr = 0; fr < total_fr; fr++) {
            float dph = twopi * hzs[fr / frames_per] / (float)OMI_SAMPLE_RATE_HZ;
            for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
                buf[i] = (int16_t)(amp * sinf(ph));
                ph += dph; if (ph > twopi) ph -= twopi;
            }
            a.playback(a.ctx, buf, OMI_FRAME_SAMPLES);
            a.capture(a.ctx, &cap[fr * OMI_FRAME_SAMPLES], OMI_FRAME_SAMPLES);   /* mic hears the acoustic output */
        }
        /* Silence the logger so nothing interleaves into the base64 stream, then dump forever
         * (repeat so the host can attach after the flash-reset and still catch a whole block). */
        esp_log_level_set("*", ESP_LOG_NONE);
        static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const uint8_t *raw = (const uint8_t *)cap;
        const int nbytes = NS * 2;
        for (;;) {
            printf("\nOMICAP-BEGIN rate=16000 samples=%d\n", NS);
            int col = 0;
            for (int i = 0; i < nbytes; i += 3) {
                uint32_t w = (uint32_t)raw[i] << 16;
                if (i + 1 < nbytes) w |= (uint32_t)raw[i+1] << 8;
                if (i + 2 < nbytes) w |= raw[i+2];
                char o[4];
                o[0] = b64[(w >> 18) & 0x3F];
                o[1] = b64[(w >> 12) & 0x3F];
                o[2] = (i + 1 < nbytes) ? b64[(w >> 6) & 0x3F] : '=';
                o[3] = (i + 2 < nbytes) ? b64[w & 0x3F] : '=';
                fwrite(o, 1, 4, stdout);
                if ((col += 4) >= 76) { putchar('\n'); col = 0; }
            }
            printf("\nOMICAP-END\n");
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
#endif

#ifdef BRIDGE_STREAM
    /* Build with -DBRIDGE_STREAM=1: stream the consumer-link bridge input (phone audio the S3
     * receives) continuously as 8 kHz G.711 µ-law over the console UART — the same wire format as
     * tools/voicelink-demo, so tools/record-wav.py captures ANY length (30-60 s) for Whisper. The
     * 16 kHz bridge is decimated 2:1 (mild 2-tap average) to fit 8 KB/s inside 115200 baud. */
    {
        omi_esp32s3_bridge_start();
        static int16_t in16[OMI_FRAME_SAMPLES];
        static uint8_t out8[OMI_FRAME_SAMPLES / 2];
        printf("OMIVOICE-ULAW-8000\n");
        fflush(stdout);
        uart_vfs_dev_port_set_tx_line_endings(UART_NUM_0, ESP_LINE_ENDINGS_LF);
        setvbuf(stdout, NULL, _IONBF, 0);
        esp_log_level_set("*", ESP_LOG_NONE);
        for (;;) {
            int n = omi_esp32s3_bridge_read_block(in16, OMI_FRAME_SAMPLES);
            if (n <= 0) continue;
            int m = 0;
            for (int i = 0; i + 1 < n; i += 2) {
                int32_t avg = ((int32_t)in16[i] + in16[i+1]) >> 1;   /* 16k -> 8k */
                out8[m++] = omi_linear2ulaw((int16_t)avg);
            }
            fwrite(out8, 1, (size_t)m, stdout);
        }
    }
#endif

#ifdef BRIDGE_CAP
    /* Build with -DBRIDGE_CAP=1: record exactly what the S3 receives over the consumer-link bridge
     * (I2S1 slave RX from the classic ESP32) into PSRAM, then base64-dump it. No mic, no speaker.
     * Localizes phone-audio distortion: if this recording is clean, distortion is added at the S3
     * speaker/amp; if it's already distorted, it's upstream (BT / classic resampler). Play phone
     * audio during the capture window. Build product with -DBRIDGE_CAP=0. */
    {
        omi_esp32s3_bridge_start();
        const int NS = 160000;   /* ~10 s at 16 kHz, ~5 s if the bridge is really running at 32 kHz */
        int16_t *cap = heap_caps_malloc((size_t)NS * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        if (cap == NULL) { ESP_LOGE(TAG, "BRIDGE_CAP: PSRAM alloc failed"); for(;;) vTaskDelay(1000); }
        ESP_LOGI(TAG, "BRIDGE_CAP: recording %d samples of bridge input (play phone audio now)...", NS);
        /* Discard the first ~0.5 s so a startup DMA backlog doesn't skew the rate measurement. */
        int16_t warm[OMI_FRAME_SAMPLES];
        for (int k = 0; k < 25; k++) omi_esp32s3_bridge_read_raw(warm, OMI_FRAME_SAMPLES);
        int64_t t0 = esp_timer_get_time();
        int got = 0;
        while (got < NS) {
            int want = (NS - got < OMI_FRAME_SAMPLES) ? (NS - got) : OMI_FRAME_SAMPLES;
            int n = omi_esp32s3_bridge_read_raw(&cap[got], want);   /* RAW: both slots interleaved */
            if (n > 0) got += n;
        }
        int64_t dt = esp_timer_get_time() - t0;
        int hz = (int)((int64_t)got * 1000000LL / (dt ? dt : 1));
        ESP_LOGI(TAG, "BRIDGE_CAP: captured %d samples in %lld ms => MEASURED RATE %d Hz (expected 16000)", got, dt / 1000, hz);
        ESP_LOGI(TAG, "BRIDGE_CAP: dumping");
        esp_log_level_set("*", ESP_LOG_NONE);
        static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const uint8_t *raw = (const uint8_t *)cap;
        const int nbytes = NS * 2;
        for (;;) {
            printf("\nOMICAP-BEGIN rate=16000 samples=%d\n", NS);
            int col = 0;
            for (int i = 0; i < nbytes; i += 3) {
                uint32_t w = (uint32_t)raw[i] << 16;
                if (i + 1 < nbytes) w |= (uint32_t)raw[i+1] << 8;
                if (i + 2 < nbytes) w |= raw[i+2];
                char o[4];
                o[0] = b64[(w >> 18) & 0x3F];
                o[1] = b64[(w >> 12) & 0x3F];
                o[2] = (i + 1 < nbytes) ? b64[(w >> 6) & 0x3F] : '=';
                o[3] = (i + 2 < nbytes) ? b64[w & 0x3F] : '=';
                fwrite(o, 1, 4, stdout);
                if ((col += 4) >= 76) { putchar('\n'); col = 0; }
            }
            printf("\nOMICAP-END\n");
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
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

    /* Per-boot session id, from the hardware RNG. 0 is not special-cased — it is a session id
     * like any other; what matters is that a reboot yields a DIFFERENT one, so receivers see
     * "new stream" rather than a flood of stale seqs. (esp_random is seeded by the RF noise
     * source once Wi-Fi is up; at this point it is at worst weakly seeded, which is fine — this
     * is a stream tag, not a secret. The AEAD's uniqueness needs only distinctness across our
     * OWN boots.) A 16-bit space collides at ~1/65536 per reboot; a collision merely reproduces
     * the OLD behaviour (dedup mutes the sender until seq catches up), it does not misdecode. */
    g_session = (uint16_t)(esp_random() & 0xFFFFu);
    ESP_LOGI(TAG, "session id: 0x%04X (new per boot)", g_session);

    omi_timesync ts;
    omi_timesync_init(&ts);
    ESP_LOGI(TAG, "core linked (timesync synced=%d)", (int)omi_timesync_is_synced(&ts));

    /* Bring up the platform ports here, sequentially, before either task runs — radio and audio
     * _start are one-shot and race if called from both tasks. */
    g_clock = omi_esp32s3_clock();
    g_radio = omi_esp32s3_radio();          /* Wi-Fi + ESP-NOW */
    g_audio = omi_esp32s3_audio();          /* I2S full-duplex */
#ifdef OMI_AEC_ESPSR
    g_aec   = omi_esp32s3_echo_noise_espsr();
    g_aec_ok = omi_esp32s3_echo_noise_espsr_ok();
    if (!g_aec_ok) {
        /* Do NOT transmit. Un-cancelled full-duplex in a shared speaker/mic shell is feedback in
         * the rider's ears — worse than a silent intercom, and a serial log is invisible in a
         * helmet. Mirrors the group-key failure path above: surface the state, never guess. */
        ESP_LOGE(TAG, "AEC init FAILED — voice TX disabled (RX still plays). "
                      "The node will not transmit rather than send un-cancelled mic audio.");
    }
#else
    g_aec   = omi_esp32s3_echo_noise_null();
    g_aec_ok = true;   /* declared build choice, not a failure — see mesh-node/CMakeLists.txt */
    ESP_LOGW(TAG, "AEC backend: NONE (-DOMI_AEC=none). No echo cancellation is linked. "
                  "Full-duplex open-mic with speaker+mic in one shell WILL feed back — this "
                  "build is for PTT/half-duplex or physically separated transducers.");
#endif
    omi_esp32s3_bridge_start();             /* Stage-B: I2S1 slave RX from the consumer-link (phone audio) */
    ESP_LOGI(TAG, "ports up: clock now_us=%llu", (unsigned long long)g_clock.now_us(g_clock.ctx));

    /* AEC pipeline queues — depth 2: one frame in flight plus one of slack. Deeper would only
     * add TX latency, since the audio task consumes exactly one per frame. */
    g_aec_in  = xQueueCreate(2, sizeof(omi_aec_job));
    g_aec_out = xQueueCreate(2, sizeof(int16_t) * OMI_FRAME_SAMPLES);
    if (g_aec_in == NULL || g_aec_out == NULL) {
        ESP_LOGE(TAG, "AEC pipeline queue alloc failed — voice TX disabled rather than run "
                      "un-cancelled (same rule as an AEC init failure)");
        g_aec_ok = false;
    }

    /* Core split: audio/voice on core 1 (Opus VAR_ARRAYS need ~64 KB), AEC + mesh on core 0.
     * The AEC used to sit inline on core 1 and cost ~7.7 ms of the 20 ms frame, leaving ~2 ms of
     * slack at ONE talker — the 8-node target needs ~25 ms and did not fit. See the aec_task
     * comment for the pipeline's one-frame latency cost. Priority 6 matches the audio task: the
     * canceller must not be starved by the mesh beacon, or the audio task finds nothing to encode. */
    xTaskCreatePinnedToCore(audio_task, "audio", 65536, NULL, 6, NULL, 1);
    if (g_aec_ok) {
        xTaskCreatePinnedToCore(aec_task, "aec", 16384, NULL, 6, NULL, 0);
    }
    xTaskCreatePinnedToCore(mesh_task, "mesh", 4096, NULL, 5, NULL, 0);

    ESP_LOGI(TAG, "boot complete; tasks started");
}
