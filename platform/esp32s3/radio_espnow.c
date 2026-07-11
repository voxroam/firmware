/*
 * Radio port — ESP-NOW broadcast. STUB.
 *
 * To implement with the board: esp_wifi init (STA, channel fixed to the group's), esp_now_init,
 * register a receive callback that queues datagrams, broadcast via esp_now_send to the
 * broadcast MAC. Broadcasts are unacked — no retransmit (matches the core's assumptions).
 * Verify on silicon: real range, loss pattern, and 802.11 MAC jitter against the sim's model.
 */
#include "omi_port_esp32s3.h"

static int broadcast(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    (void)data;
    (void)len;
    return -1;  /* TODO: esp_now_send to broadcast MAC */
}

static int receive(void *ctx, uint8_t *buf, size_t buf_cap)
{
    (void)ctx;
    (void)buf;
    (void)buf_cap;
    return -1;  /* TODO: pop from the receive-callback queue */
}

omi_radio_port omi_esp32s3_radio(void)
{
    omi_radio_port p = { .ctx = NULL, .broadcast = broadcast, .receive = receive };
    return p;
}
