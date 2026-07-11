/*
 * mesh-node entry point (ESP32-S3).
 *
 * Scaffolding stage: proves the portable core and the platform ports link into a real S3
 * firmware image, and lays out the dual-core split (audio on core 1, mesh on core 0 — per
 * CLAUDE.md). The audio/mesh tasks are placeholders until the I2S / ESP-NOW / esp-sr backends
 * are filled in and verified on the board.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi_port_esp32s3.h"

static const char *TAG = "mesh-node";

/* Audio path: I2S capture -> Opus encode -> (mesh) -> decode -> AEC -> playback. Core 1. */
static void audio_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "audio task up on core %d (I2S + Opus + AEC backends: TODO)", xPortGetCoreID());
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* Mesh coordination: ESP-NOW + beacon/timesync + slot claiming + self-heal. Core 0. */
static void mesh_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "mesh task up on core %d (ESP-NOW + TDMA + self-heal backends: TODO)", xPortGetCoreID());
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "open-mesh-intercom mesh-node boot (ESP32-S3)");

    /* Real port (esp_timer); confirms a platform backend links and runs. */
    omi_clock_port clk = omi_esp32s3_clock();
    ESP_LOGI(TAG, "clock port: now_us=%llu", (unsigned long long)clk.now_us(clk.ctx));

    /* Confirm a portable core module is compiled into the image and callable on-target. */
    omi_timesync ts;
    omi_timesync_init(&ts);
    ESP_LOGI(TAG, "core timesync linked (synced=%d)", (int)omi_timesync_is_synced(&ts));

    /* Dual-core split: pin audio to core 1, mesh to core 0. */
    xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(mesh_task, "mesh", 4096, NULL, 5, NULL, 0);

    ESP_LOGI(TAG, "boot complete; tasks started");
}
