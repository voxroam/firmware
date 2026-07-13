/*
 * ESP32-S3 backends for the core port interfaces (omi/ports.h).
 *
 * Each factory returns a filled-in port vtable. The clock port is real (esp_timer); radio,
 * audio, and echo/noise are stubs to implement and verify WITH the board — they touch
 * peripherals (ESP-NOW, I2S, esp-sr) whose behavior can only be confirmed on silicon.
 */
#ifndef OMI_PORT_ESP32S3_H
#define OMI_PORT_ESP32S3_H

#include "omi/ports.h"

omi_clock_port      omi_esp32s3_clock(void);       /* real: esp_timer */
omi_radio_port      omi_esp32s3_radio(void);       /* stub: ESP-NOW */
omi_audio_port      omi_esp32s3_audio(void);       /* stub: I2S */
omi_echo_noise_port omi_esp32s3_echo_noise(void);  /* stub: esp-sr AFE */

/* Arrival timestamp (esp_timer µs) of the datagram from the last radio receive() — a
 * device-specific measurement hook for soft-TDMA jitter, outside the portable interface. */
#include <stdint.h>
int64_t omi_esp32s3_radio_last_rx_us(void);

/* Cumulative count of frames dropped at the RX queue (full → overflow) — the direct
 * saturation signal for the synthetic multi-stream load sweep. */
uint32_t omi_esp32s3_radio_rx_drops(void);

#endif /* OMI_PORT_ESP32S3_H */
