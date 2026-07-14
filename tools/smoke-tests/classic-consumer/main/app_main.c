// classic-consumer smoke test — verifies the ESP32 (classic) Bluetooth-Classic radio and the
// A2DP sink path that will carry the rider's own phone audio into their node.
//   1. BT controller + Bluedroid come up in Classic (BR/EDR) mode
//   2. A2DP sink initializes and the node is discoverable as "Voxroam-Consumer-Test"
//   3. BT-Classic inquiry runs (radio TX/RX proof)
//   4. Once a phone connects and plays audio, incoming PCM bytes are counted -> end-to-end proof
//
// No I2S/DAC/amp wiring needed: received audio is counted, not played. This tool auto-accepts
// pairing (Just Works) — that is a BENCH-TEST convenience only, never do this in product firmware.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"

#define DEV_NAME "Voxroam-Consumer-Test"

static volatile uint32_t g_pcm_bytes = 0;
static volatile bool     g_connected = false;

static void a2d_data_cb(const uint8_t *buf, uint32_t len)
{
    (void) buf;
    g_pcm_bytes += len;   // count only; no playback needed for a smoke test
}

static void a2d_cb(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p)
{
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        printf("[INFO] A2DP connection state=%d\n", p->conn_stat.state);
        if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            g_connected = true;
            printf("[PASS] A2DP connected\n");
        } else if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            g_connected = false;
        }
        break;
    case ESP_A2D_AUDIO_STATE_EVT:
        printf("[INFO] A2DP audio state=%d\n", p->audio_stat.state);
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        printf("[INFO] A2DP codec configured (type=%d)\n", p->audio_cfg.mcc.type);
        break;
    default:
        break;
    }
}

static void gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_BT_GAP_DISC_RES_EVT: {
        uint8_t *a = p->disc_res.bda;
        printf("[INFO] inquiry saw device %02x:%02x:%02x:%02x:%02x:%02x\n",
               a[0], a[1], a[2], a[3], a[4], a[5]);
        break;
    }
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        printf("[INFO] inquiry %s\n",
               p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED ? "stopped" : "started");
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            printf("[INFO] paired with \"%s\"\n", p->auth_cmpl.device_name);
        } else {
            printf("[WARN] pairing failed, stat=%d\n", p->auth_cmpl.stat);
        }
        break;
    case ESP_BT_GAP_CFM_REQ_EVT:
        printf("[INFO] pairing confirm request -> auto-accept (bench test only)\n");
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    case ESP_BT_GAP_KEY_NOTIF_EVT:
        printf("[INFO] passkey: %06lu\n", (unsigned long) p->key_notif.passkey);
        break;
    default:
        break;
    }
}

// AVRCP must be initialized even though this test doesn't use remote control: phones open an
// AVRCP channel alongside A2DP audio, and Bluedroid dereferences the AVRC handlers when they do.
// Without init that is a NULL/garbage deref -> LoadProhibited panic the moment audio starts.
static void avrc_ct_cb(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *p)
{
    if (event == ESP_AVRC_CT_CONNECTION_STATE_EVT) {
        printf("[INFO] AVRC controller connection state=%d\n", p->conn_stat.connected);
    }
}

static void avrc_tg_cb(esp_avrc_tg_cb_event_t event, esp_avrc_tg_cb_param_t *p)
{
    if (event == ESP_AVRC_TG_CONNECTION_STATE_EVT) {
        printf("[INFO] AVRC target connection state=%d\n", p->conn_stat.connected);
    }
}

static void monitor_task(void *arg)
{
    (void) arg;
    uint32_t last = 0;
    bool announced = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        uint32_t now = g_pcm_bytes;
        if (g_connected || now != last) {
            printf("[INFO] A2DP PCM received: %lu bytes total (+%lu in 2s)\n",
                   (unsigned long) now, (unsigned long) (now - last));
        }
        if (now > 0 && !announced) {
            printf("[PASS] A2DP stream: audio data flowing from phone (end-to-end BT-Classic OK)\n");
            announced = true;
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

    printf("\n===== classic-consumer smoke test =====\n");
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BT);
    printf("[INFO] target=%s cores=%d silicon_rev=%d\n", CONFIG_IDF_TARGET, ci.cores, ci.revision);
    printf("[INFO] MAC(BT)=%02x:%02x:%02x:%02x:%02x:%02x\n",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // The S3 has NO Bluetooth-Classic — this firmware is only valid on the classic ESP32.
    if (strcmp(CONFIG_IDF_TARGET, "esp32") != 0) {
        printf("[FAIL] built for %s — A2DP/BT-Classic needs the classic ESP32. Run `idf.py set-target esp32`\n",
               CONFIG_IDF_TARGET);
        printf("[VERDICT] FAIL\n");
        return;
    }

    // Classic-only: hand the BLE controller RAM back before init.
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    printf("[PASS] BT controller enabled (Classic BR/EDR)\n");

    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    printf("[PASS] Bluedroid stack enabled\n");

    ESP_ERROR_CHECK(esp_bt_gap_register_callback(gap_cb));
    ESP_ERROR_CHECK(esp_bt_gap_set_device_name(DEV_NAME));

    // Secure Simple Pairing, "Just Works" (no display/keyboard). Bench-test convenience.
    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
    ESP_ERROR_CHECK(esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap)));

    // AVRCP controller + target — required so the phone's AVRCP channel has valid handlers.
    ESP_ERROR_CHECK(esp_avrc_ct_init());
    ESP_ERROR_CHECK(esp_avrc_ct_register_callback(avrc_ct_cb));
    ESP_ERROR_CHECK(esp_avrc_tg_init());
    ESP_ERROR_CHECK(esp_avrc_tg_register_callback(avrc_tg_cb));
    esp_avrc_rn_evt_cap_mask_t rn_cap = {0};
    esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &rn_cap, ESP_AVRC_RN_VOLUME_CHANGE);
    ESP_ERROR_CHECK(esp_avrc_tg_set_rn_evt_cap(&rn_cap));
    printf("[PASS] AVRCP (controller + target) initialized\n");

    ESP_ERROR_CHECK(esp_a2d_register_callback(a2d_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_register_data_callback(a2d_data_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_init());
    printf("[PASS] A2DP sink initialized\n");

    ESP_ERROR_CHECK(esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE));
    printf("[INFO] discoverable as \"%s\" — pair your phone and play audio\n", DEV_NAME);

    // Radio proof independent of a phone: run a general inquiry (~10 s at 8 * 1.28 s).
    ESP_ERROR_CHECK(esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0));
    printf("[INFO] BT-Classic inquiry started (radio TX/RX proof)\n");

    xTaskCreate(monitor_task, "mon", 3072, NULL, 5, NULL);
    printf("\n[VERDICT] init PASS — now connect a phone; watch for the 'A2DP stream' PASS line.\n");
}
