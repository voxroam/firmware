/*
 * mesh-node entry point (ESP32-S3).
 *
 * Scaffolding stage: proves the portable core, the platform ports, and the provisioning
 * portal link into a real S3 firmware image, and lays out the dual-core split (audio on
 * core 1, mesh on core 0 — per CLAUDE.md). Peripheral backends (I2S / ESP-NOW / esp-sr) are
 * stubs until verified on the board.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"

#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi/crypto.h"
#include "omi_port_esp32s3.h"
#include "provisioning.h"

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

    esp_err_t nv = nvs_flash_init();
    if (nv == ESP_ERR_NVS_NO_FREE_PAGES || nv == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* No binding phrase yet → bring up the provisioning portal. Production gates this behind a
     * long-press of the PTT button; auto-start-when-unconfigured is the bring-up convenience
     * (it never silently defaults a phrase — an unconfigured node serves the portal). */
    if (!omi_prov_is_configured()) {
        ESP_LOGW(TAG, "unconfigured — starting SoftAP provisioning portal");
        omi_prov_start();  /* does not return: reboots when a phrase is saved */
    }

    char phrase[160];
    int plen = omi_prov_load_phrase(phrase, sizeof(phrase));
    ESP_LOGI(TAG, "configured: binding phrase loaded (%d chars)", plen);

    /* Derive the group identity + key from the phrase (PSA PBKDF2 + AES-CCM). */
    omi_group group;
    if (plen > 0 && omi_group_derive(phrase, (size_t)plen, &group) == 0) {
        ESP_LOGI(TAG, "group derived: uid=0x%08X", (unsigned)group.uid);
    } else {
        ESP_LOGE(TAG, "group key derivation failed");
    }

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
