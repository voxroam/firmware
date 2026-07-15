/*
 * Radio port — ESP-NOW broadcast. First-attempt implementation (compiles; verify on board).
 *
 * STA mode on a fixed channel, ESP-NOW broadcast to FF:FF:FF:FF:FF:FF. Received frames are
 * queued by the Wi-Fi task callback and drained by receive(). Broadcasts are unacked and
 * dropped-if-queue-full — matching the core's assumptions (no retransmit).
 *
 * UNVERIFIED until run on silicon. Things to confirm on the board: real range/loss, the queue
 * depth vs. the 20 ms frame cadence. Uses the STANDARD protocol (not WIFI_PROTOCOL_LR) — see
 * firmware/docs/range.md for the LR-mode-vs-range trade (LR ~450 m vs standard ~200-350 m).
 * Channel is fixed for now; later derive it from the group.
 */
#include "omi_port_esp32s3.h"

#include <string.h>
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static const char *TAG = "radio";

#define ESPNOW_CHANNEL   1
#define ESPNOW_MAX_LEN   250   /* ESP-NOW v1 payload cap */
#define RX_QUEUE_DEPTH   8

static const uint8_t BROADCAST_MAC[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

typedef struct {
    uint8_t data[ESPNOW_MAX_LEN];
    uint8_t len;
    int8_t  rssi;    /* per-datagram receive strength (dBm) from the Wi-Fi RX metadata */
    int64_t rx_us;   /* arrival timestamp taken in the Wi-Fi RX callback (true, not drain time) */
} rx_item_t;

static QueueHandle_t s_rx_queue;
static bool s_started;
static int64_t s_last_rx_us;         /* arrival time of the most recently receive()'d datagram */
static int s_last_rx_rssi;           /* RSSI (dBm) of the most recently receive()'d datagram */
static volatile uint32_t s_rx_drops; /* frames dropped because the RX queue was full (overflow) */

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len <= 0 || len > ESPNOW_MAX_LEN) {
        return;
    }
    rx_item_t item;
    memcpy(item.data, data, (size_t)len);
    item.len = (uint8_t)len;
    item.rssi = (int8_t)info->rx_ctrl->rssi;
    item.rx_us = esp_timer_get_time();   /* stamp at actual arrival, before queueing */
    /* Drop if full — unacked broadcast has no backpressure. Count the drop: RX-queue overflow
     * is the direct saturation signal the synthetic-load sweep measures. */
    if (xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        s_rx_drops++;
    }
}

/* Count of frames dropped at the RX queue because it was full (overflow). Device-specific
 * measurement hook (not part of the portable omi_radio_port) for the load sweep. */
uint32_t omi_esp32s3_radio_rx_drops(void)
{
    return s_rx_drops;
}

/* Arrival timestamp (esp_timer µs) of the datagram returned by the last receive() call.
 * Device-specific measurement hook (not part of the portable omi_radio_port) for TDMA jitter. */
int64_t omi_esp32s3_radio_last_rx_us(void)
{
    return s_last_rx_us;
}

/* RSSI (dBm) of the datagram returned by the last receive() call. Device-specific measurement
 * hook (not part of the portable omi_radio_port) feeding the per-talker link stats. */
int omi_esp32s3_radio_last_rx_rssi(void)
{
    return s_last_rx_rssi;
}

static int broadcast(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    if (len == 0 || len > ESPNOW_MAX_LEN) {
        return -1;
    }
    esp_err_t err = esp_now_send(BROADCAST_MAC, data, len);
    return (err == ESP_OK) ? (int)len : -1;
}

static int receive(void *ctx, uint8_t *buf, size_t buf_cap)
{
    (void)ctx;
    rx_item_t item;
    if (xQueueReceive(s_rx_queue, &item, 0) != pdTRUE) {
        return 0;  /* nothing pending */
    }
    if (item.len > buf_cap) {
        return -1;
    }
    memcpy(buf, item.data, item.len);
    s_last_rx_us = item.rx_us;
    s_last_rx_rssi = item.rssi;
    return item.len;
}

static void radio_start(void)
{
    if (s_started) {
        return;
    }

    s_rx_queue = xQueueCreate(RX_QUEUE_DEPTH, sizeof(rx_item_t));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
#ifdef LOW_TX_POWER
    esp_wifi_set_max_tx_power(20);   /* 5 dBm: shrink the radio current spike for a weak board (bench-only) */
#endif
    ESP_ERROR_CHECK(esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));  /* low latency for voice */

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));

    esp_now_peer_info_t peer = { 0 };
    memcpy(peer.peer_addr, BROADCAST_MAC, 6);
    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    s_started = true;
    ESP_LOGI(TAG, "ESP-NOW up on channel %d (STA broadcast)", ESPNOW_CHANNEL);
}

omi_radio_port omi_esp32s3_radio(void)
{
    radio_start();
    omi_radio_port p = { .ctx = NULL, .broadcast = broadcast, .receive = receive };
    return p;
}
