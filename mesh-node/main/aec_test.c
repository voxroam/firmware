/*
 * On-device AEC test (build with -DAEC_TEST=1). Drives esp-sr's echo canceller (esp_aec.h) with
 * a software echo (echo_sim) and reports ERLE — echo return loss enhancement, the dB by which
 * the echo is reduced. Runs instead of the mesh; no radio/audio hardware, no speaker.
 *
 *   reference (speech-shaped noise) --echo_sim--> echo --> mic (= echo [+ noise])
 *   feed (mic, ref) to aec_process -> cancelled out -> ERLE = 10log10(E_mic/E_out)
 *
 * The reference is on-device broadband so the adaptive filter is well excited; near-end is
 * silent so the residual IS the uncancelled echo (a clean ERLE). Validates that esp-sr cancels a
 * plausible echo and how level/noise affect it — NOT helmet sign-off (firmware/docs/aec.md): the
 * echo is simulated, not the real enclosure. Runs in its own large-stack task (the DSP is heavy).
 */
#ifdef AEC_TEST
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "esp_aec.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"   /* esp_afe_handle_from_config */
#include "echo_sim.h"

static const char *TAG = "aec-test";

static int16_t *aligned16(int n) { return heap_caps_aligned_alloc(16, (size_t)n * sizeof(int16_t), MALLOC_CAP_DEFAULT); }

static void run_erle(const char *label, float coupling_db, int with_noise)
{
    aec_handle_t *h = aec_create(16000, 4, 1, AEC_MODE_VOIP_HIGH_PERF);
    if (h == NULL) { ESP_LOGE(TAG, "aec_create failed"); return; }
    int chunk = aec_get_chunksize(h);
    ESP_LOGI(TAG, "%s: created, chunk=%d", label, chunk);

    int16_t *ref  = aligned16(chunk);
    int16_t *mic  = aligned16(chunk);
    int16_t *out  = aligned16(chunk);
    int16_t *echo = aligned16(chunk);
    if (!ref || !mic || !out || !echo) { ESP_LOGE(TAG, "alloc failed"); return; }

    omi_echo_sim sim;
    omi_echo_sim_init(&sim, 128, 256, coupling_db, 20000.0f, 1 /* colored */);

    uint32_t seed = 2463534242u;
    double lp = 0.0, nb = 0.0, nlp = 0.0;
    int total = (int)(12.0 * 16000.0 / chunk);   /* ~12 s of audio */
    int warm  = (int)(3.0  * 16000.0 / chunk);   /* skip ~3 s for filter convergence */
    double e_mic = 0.0, e_out = 0.0;

    for (int c = 0; c < total; c++) {
        for (int i = 0; i < chunk; i++) {
            seed = seed * 1664525u + 1013904223u;
            double w = ((double)((seed >> 9) & 0xFFFF) - 32768.0) / 32768.0;
            lp += 0.15 * (w - lp);                 /* low-passed white -> speech-ish spectrum */
            double r = lp * 9000.0;
            ref[i] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        omi_echo_sim_process(&sim, ref, echo, chunk);
        for (int i = 0; i < chunk; i++) {
            int v = echo[i];
            if (with_noise) {                       /* local mic noise (not in the reference) */
                seed = seed * 1664525u + 1013904223u;
                double w = ((double)((seed >> 9) & 0xFFFF) - 32768.0) / 32768.0;
                nb = 0.98 * nb + 0.05 * w;
                nlp += 0.06 * (nb - nlp);
                v += (int)(nlp * 30000.0);
            }
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            mic[i] = (int16_t)v;
        }
        aec_process(h, mic, ref, out);
        if (c >= warm) {
            for (int i = 0; i < chunk; i++) {
                e_mic += (double)mic[i] * mic[i];
                e_out += (double)out[i] * out[i];
            }
        }
    }

    double erle = (e_out > 0.0) ? 10.0 * log10(e_mic / e_out) : 99.0;
    ESP_LOGI(TAG, "%-18s ERLE=%5.1f dB  (chunk=%d coupling=%+.0fdB noise=%d)",
             label, erle, chunk, (double)coupling_db, with_noise);

    aec_destroy(h);
    heap_caps_free(ref); heap_caps_free(mic); heap_caps_free(out); heap_caps_free(echo);
}

/* Full AFE (feed/fetch pipeline): AEC + WebRTC noise suppression. The AFE processes in its own
 * internal task, so feed and fetch MUST run on separate caller tasks — driving both from one
 * task deadlocks. Feed runs here (below); fetch runs in run_afe. Measures total reduction
 * = 10log10(mean E_mic_in / mean E_afe_out). */
typedef struct {
    const esp_afe_sr_iface_t *afe;
    esp_afe_sr_data_t *data;
    int fchunk, fnch, total, warm;
    float coupling_db; int with_echo, with_noise;
    double e_mic; long n_mic;      /* input mean-square accumulators (feed task) */
    volatile int done;
} afe_ctx_t;

static void afe_feed_task(void *arg)
{
    afe_ctx_t *x = arg;
    int fchunk = x->fchunk, fnch = x->fnch;
    int16_t *feed = heap_caps_aligned_alloc(16, (size_t)fchunk * fnch * sizeof(int16_t), MALLOC_CAP_DEFAULT);
    int16_t *ref  = aligned16(fchunk);
    int16_t *mic  = aligned16(fchunk);
    int16_t *echo = aligned16(fchunk);
    omi_echo_sim sim;
    omi_echo_sim_init(&sim, 128, 256, x->coupling_db, 20000.0f, 1);
    uint32_t seed = 2463534242u;
    double lp = 0.0, nb = 0.0, nlp = 0.0;

    for (int c = 0; c < x->total; c++) {
        for (int i = 0; i < fchunk; i++) {
            seed = seed * 1664525u + 1013904223u;
            double w = ((double)((seed >> 9) & 0xFFFF) - 32768.0) / 32768.0;
            lp += 0.15 * (w - lp);
            double r = x->with_echo ? lp * 9000.0 : 0.0;
            ref[i] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        omi_echo_sim_process(&sim, ref, echo, fchunk);
        for (int i = 0; i < fchunk; i++) {
            int v = x->with_echo ? echo[i] : 0;
            if (x->with_noise) {
                seed = seed * 1664525u + 1013904223u;
                double w = ((double)((seed >> 9) & 0xFFFF) - 32768.0) / 32768.0;
                nb = 0.98 * nb + 0.05 * w;
                nlp += 0.06 * (nb - nlp);
                v += (int)(nlp * 30000.0);
            }
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            mic[i] = (int16_t)v;
            feed[fnch * i]     = mic[i];
            feed[fnch * i + 1] = ref[i];
        }
        x->afe->feed(x->data, feed);
        if (c >= x->warm) {
            for (int i = 0; i < fchunk; i++) x->e_mic += (double)mic[i] * mic[i];
            x->n_mic += fchunk;
        }
        if ((c & 3) == 0) vTaskDelay(1);   /* yield: echo_sim is heavy, don't starve the WDT */
    }
    heap_caps_free(feed); heap_caps_free(ref); heap_caps_free(mic); heap_caps_free(echo);
    x->done = 1;
    vTaskDelete(NULL);
}

static void run_afe(const char *label, float coupling_db, int with_echo, int with_noise)
{
    afe_config_t *cfg = afe_config_init("MR", NULL, AFE_TYPE_VC, AFE_MODE_HIGH_PERF);
    if (cfg == NULL) { ESP_LOGE(TAG, "afe_config_init failed"); return; }
    cfg->wakenet_init = false;
    cfg->vad_init     = false;
    cfg->agc_init     = false;
    cfg->aec_init     = true;
    cfg->ns_init      = true;
    cfg->afe_ns_mode  = AFE_NS_MODE_WEBRTC;               /* no neural model needed */
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;

    const esp_afe_sr_iface_t *afe = esp_afe_handle_from_config(cfg);
    esp_afe_sr_data_t *data = afe->create_from_config(cfg);
    if (data == NULL) { ESP_LOGE(TAG, "afe create_from_config failed"); afe_config_free(cfg); return; }
    int fchunk = afe->get_feed_chunksize(data);
    int fnch   = afe->get_feed_channel_num(data);
    ESP_LOGI(TAG, "%s: AFE feed_chunk=%d nch=%d", label, fchunk, fnch);

    static afe_ctx_t ctx;   /* run_afe calls are sequential → one shared ctx is fine */
    ctx.afe = afe; ctx.data = data; ctx.fchunk = fchunk; ctx.fnch = fnch;
    ctx.total = (int)(10.0 * 16000.0 / fchunk); ctx.warm = (int)(3.0 * 16000.0 / fchunk);
    ctx.coupling_db = coupling_db; ctx.with_echo = with_echo; ctx.with_noise = with_noise;
    ctx.e_mic = 0.0; ctx.n_mic = 0; ctx.done = 0;

    /* feed on core 0; fetch below on this (core 1) task — decoupled, no deadlock */
    xTaskCreatePinnedToCore(afe_feed_task, "afe_feed", 32768, &ctx, 5, NULL, 0);

    double e_out = 0.0; long n_out = 0; int got = 0;
    for (;;) {
        afe_fetch_result_t *res = afe->fetch_with_delay(data, pdMS_TO_TICKS(200));
        if (res && res->data && res->data_size > 0) {
            got++;
            if (got >= ctx.warm) {
                int ns = res->data_size / (int)sizeof(int16_t);
                for (int i = 0; i < ns; i++) e_out += (double)res->data[i] * res->data[i];
                n_out += ns;
            }
            if (got >= ctx.total) break;
        } else if (ctx.done) {
            break;   /* feed finished and nothing more to drain */
        }
    }
    while (!ctx.done) vTaskDelay(pdMS_TO_TICKS(10));

    double ms_mic = ctx.n_mic ? ctx.e_mic / ctx.n_mic : 0.0;
    double ms_out = n_out ? e_out / n_out : 0.0;
    double red = (ms_out > 0.0) ? 10.0 * log10(ms_mic / ms_out) : 60.0;
    if (red > 60.0) red = 60.0;   /* output ~silence (near-total removal); report the floor */
    ESP_LOGI(TAG, "%-18s reduction=%4.1f dB%s  (echo=%d noise=%d, AEC+NS)",
             label, red, (red >= 60.0) ? " (out~silence)" : "", with_echo, with_noise);

    afe->destroy(data);
    afe_config_free(cfg);
}

static void aec_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "esp-sr AEC test: echo_sim -> aec_process -> ERLE (core %d)", xPortGetCoreID());
    run_erle("echo only -6dB",  -6.0f, 0);
    run_erle("echo+noise -6dB", -6.0f, 1);
    run_erle("strong echo 0dB",  0.0f, 0);

    ESP_LOGI(TAG, "--- full AFE (AEC + WebRTC noise suppression) ---");
    run_afe("AFE echo only",  -6.0f, 1, 0);
    run_afe("AFE noise only",  0.0f, 0, 1);
    run_afe("AFE echo+noise", -6.0f, 1, 1);

    ESP_LOGI(TAG, "done (higher = more removed)");
    for (;;) vTaskDelay(pdMS_TO_TICKS(2000));
}

void aec_test_run(void)
{
    /* Dedicated task: the AEC DSP needs far more stack than the main task, pin to core 1. */
    xTaskCreatePinnedToCore(aec_task, "aec_test", 49152, NULL, 5, NULL, 1);
    for (;;) vTaskDelay(pdMS_TO_TICKS(2000));
}
#endif /* AEC_TEST */
