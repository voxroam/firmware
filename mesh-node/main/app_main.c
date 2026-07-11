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

#include "esp_mac.h"
#include "omi/ports.h"
#include "omi/timesync.h"
#include "omi/crypto.h"
#include "omi/beacon.h"
#include "omi/opus_codec.h"
#include "omi_port_esp32s3.h"
#include "provisioning.h"

static const char *TAG = "mesh-node";

/* Audio path (target): I2S capture -> AEC -> Opus encode -> mesh -> decode -> playback. Core 1.
 * First-flash test: a mic -> (AEC passthrough) -> speaker LOOPBACK — proves I2S capture +
 * playback. Expect howl on an open mic near the speaker (that is the AEC's job, still a stub);
 * fine for a quick "audio works" check, and the natural base to insert Opus + mesh next. */
static void audio_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "audio task up on core %d (I2S loopback; Opus/mesh/AEC next)", xPortGetCoreID());

    omi_audio_port audio = omi_esp32s3_audio();
    omi_echo_noise_port aec = omi_esp32s3_echo_noise();

    int16_t mic[OMI_FRAME_SAMPLES];
    int16_t ref[OMI_FRAME_SAMPLES] = { 0 };  /* no speaker reference wired yet */

    for (;;) {
        int n = audio.capture(audio.ctx, mic, OMI_FRAME_SAMPLES);
        if (n > 0) {
            aec.process(aec.ctx, mic, ref, n);   /* passthrough for now */
            audio.playback(audio.ctx, mic, n);
        }
    }
}

/* Mesh coordination: ESP-NOW + beacon/timesync + slot claiming + self-heal. Core 0.
 * First-flash test: broadcast a beacon every second and log any beacon heard from a peer.
 * Two boards with the same phrase should see each other — proves radio + antenna + core codec.
 * (Full timesync/slots/self-heal orchestration comes once the link is confirmed.) */
static void mesh_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "mesh task up on core %d", xPortGetCoreID());

    omi_radio_port radio = omi_esp32s3_radio();
    omi_clock_port clk = omi_esp32s3_clock();

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    uint8_t self_uid = mac[5];  /* provisional node id from MAC */

    uint8_t wire[OMI_BEACON_WIRE_LEN];
    uint8_t rx[256];

    for (;;) {
        omi_beacon b = {
            .master_id = self_uid,
            .epoch = 0,
            .master_time_us = clk.now_us(clk.ctx),
        };
        omi_beacon_encode(&b, wire, sizeof(wire));
        radio.broadcast(radio.ctx, wire, sizeof(wire));

        int n;
        while ((n = radio.receive(radio.ctx, rx, sizeof(rx))) > 0) {
            omi_beacon rb;
            if (omi_beacon_decode(rx, (size_t)n, &rb) == 0 && rb.master_id != self_uid) {
                ESP_LOGI(TAG, "heard peer uid=%u t=%llu", rb.master_id,
                         (unsigned long long)rb.master_time_us);
            }
        }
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
