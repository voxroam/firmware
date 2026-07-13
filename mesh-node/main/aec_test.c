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

static void aec_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "esp-sr AEC test: echo_sim -> aec_process -> ERLE (core %d)", xPortGetCoreID());
    run_erle("echo only -6dB",  -6.0f, 0);
    run_erle("echo+noise -6dB", -6.0f, 1);
    run_erle("strong echo 0dB",  0.0f, 0);
    ESP_LOGI(TAG, "done (higher ERLE = more echo removed)");
    for (;;) vTaskDelay(pdMS_TO_TICKS(2000));
}

void aec_test_run(void)
{
    /* Dedicated task: the AEC DSP needs far more stack than the main task, pin to core 1. */
    xTaskCreatePinnedToCore(aec_task, "aec_test", 49152, NULL, 5, NULL, 1);
    for (;;) vTaskDelay(pdMS_TO_TICKS(2000));
}
#endif /* AEC_TEST */
