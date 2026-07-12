// s3-node smoke test — verifies the two things esptool cannot:
//   1. external octal PSRAM (alloc + write/read verify)  — needed for Opus/AEC/mesh buffers
//   2. the 2.4 GHz radio (WiFi scan + ESP-NOW init/broadcast) — the mesh carrier
// Prints structured [PASS]/[FAIL]/[INFO]/[WARN] lines and a final [VERDICT].
// This does NOT test the audio path or the mesh protocol — only that the silicon works.

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_now.h"

static int g_fails = 0;
#define REPORT(cond, name) do { \
    if (cond) { printf("[PASS] %s\n", (name)); } \
    else      { printf("[FAIL] %s\n", (name)); g_fails++; } \
  } while (0)

static void banner_chip_info(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    printf("[INFO] target=%s cores=%d silicon_rev=%d\n", CONFIG_IDF_TARGET, ci.cores, ci.revision);
    printf("[INFO] MAC(STA)=%02x:%02x:%02x:%02x:%02x:%02x\n",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("[INFO] internal heap free=%u bytes\n", (unsigned) esp_get_free_heap_size());

    // Sanity: this firmware is only meaningful on an S3 (BLE-only, has the DSP the mesh uses).
    if (strcmp(CONFIG_IDF_TARGET, "esp32s3") != 0) {
        printf("[FAIL] built for %s, not esp32s3 — run `idf.py set-target esp32s3`\n", CONFIG_IDF_TARGET);
        g_fails++;
    }
}

static void test_psram(void)
{
    if (!esp_psram_is_initialized()) {
        // No fallback: this is a hard fail. On N16R8 PSRAM must come up; if it doesn't the
        // board variant is wrong (not R8) or the octal-PSRAM pins are bad.
        printf("[FAIL] PSRAM not initialized (wrong board variant, or octal PSRAM fault)\n");
        g_fails++;
        return;
    }
    size_t sz = esp_psram_get_size();
    printf("[INFO] PSRAM detected: %u bytes (%.2f MB)\n", (unsigned) sz, sz / 1048576.0);
    if (sz < (size_t) 8 * 1024 * 1024) {
        printf("[WARN] PSRAM < 8 MB — N16R8 spec is 8 MB octal; verify what you received\n");
    }

    // Exercise a 1 MB buffer in PSRAM: write a deterministic pattern, read it back.
    const size_t n = 1024 * 1024;
    uint8_t *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (p == NULL) {
        printf("[FAIL] heap_caps_malloc(%u, SPIRAM) failed\n", (unsigned) n);
        g_fails++;
        return;
    }
    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t) (i * 131u + 7u);
    }
    int ok = 1;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != (uint8_t) (i * 131u + 7u)) { ok = 0; break; }
    }
    free(p);
    REPORT(ok, "PSRAM 1 MB write/read verify");
}

static void test_radio(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    // Blocking active scan. Completing it proves TX (probe requests) + RX (beacons) + PLL.
    wifi_scan_config_t sc = { .show_hidden = true };
    esp_err_t e = esp_wifi_scan_start(&sc, true);
    if (e != ESP_OK) {
        printf("[FAIL] esp_wifi_scan_start: %s\n", esp_err_to_name(e));
        g_fails++;
        return;
    }
    REPORT(true, "2.4 GHz radio scan completed (TX probe + RX beacon)");

    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    printf("[INFO] scan found %u AP(s)\n", num);
    if (num == 0) {
        // Honest: 0 could be a dead RX path OR simply no networks nearby. Not a hard fail.
        printf("[WARN] 0 APs — retry near a known WiFi network; persistent 0 suggests RX fault\n");
    } else {
        uint16_t show = num > 8 ? 8 : num;
        wifi_ap_record_t recs[8];
        esp_wifi_scan_get_ap_records(&show, recs);
        for (int i = 0; i < show; i++) {
            printf("[INFO]   AP ssid=\"%s\" rssi=%d ch=%d\n",
                   (char *) recs[i].ssid, recs[i].rssi, recs[i].primary);
        }
    }

    // ESP-NOW rides the same PHY as the mesh will. Prove the stack loads and a broadcast queues.
    esp_err_t en = esp_now_init();
    REPORT(en == ESP_OK, "ESP-NOW init");
    if (en == ESP_OK) {
        uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
        esp_now_peer_info_t peer = {0};
        memcpy(peer.peer_addr, bcast, 6);
        peer.channel = 0;
        peer.ifidx   = WIFI_IF_STA;
        peer.encrypt = false;
        esp_now_add_peer(&peer);
        const char *msg = "OMI-SMOKE";
        esp_err_t se = esp_now_send(bcast, (const uint8_t *) msg, strlen(msg));
        // Broadcast is unacked (per project constraints) — send returning OK is all we can assert.
        REPORT(se == ESP_OK, "ESP-NOW broadcast enqueued (unacked, cannot confirm delivery solo)");
    }
}

void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    printf("\n===== s3-node smoke test =====\n");
    banner_chip_info();
    printf("----- PSRAM -----\n");
    test_psram();
    printf("----- radio -----\n");
    test_radio();

    printf("\n[VERDICT] %s (%d failure(s))\n", g_fails == 0 ? "PASS" : "FAIL", g_fails);
    printf("Note: audio path (mic/speaker/AEC) and the mesh protocol are NOT tested here.\n");
}
