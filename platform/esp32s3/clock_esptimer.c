/* Clock port — esp_timer monotonic microseconds. Real (no external peripheral). */
#include "omi_port_esp32s3.h"
#include "esp_timer.h"

static uint64_t now_us(void *ctx)
{
    (void)ctx;
    return (uint64_t)esp_timer_get_time();
}

omi_clock_port omi_esp32s3_clock(void)
{
    omi_clock_port p = { .ctx = NULL, .now_us = now_us };
    return p;
}
