/*
 * ESP32-S3 backends for the core port interfaces (omi/ports.h).
 *
 * Each factory returns a filled-in port vtable. All are real implementations, verified on
 * silicon. The esp-sr echo/noise backend lives in its own component
 * (platform/esp32s3_espsr) so a -DOMI_AEC=none build links no esp-sr at all; see
 * ../../LICENSE-EXCEPTION.txt for why that separation exists.
 */
#ifndef OMI_PORT_ESP32S3_H
#define OMI_PORT_ESP32S3_H

#include <stdbool.h>
#include <stdint.h>
#include "omi/ports.h"

omi_clock_port      omi_esp32s3_clock(void);       /* real: esp_timer */
omi_radio_port      omi_esp32s3_radio(void);       /* real: ESP-NOW */
omi_audio_port      omi_esp32s3_audio(void);       /* real: I2S full-duplex */
omi_echo_noise_port omi_esp32s3_echo_noise_null(void);  /* no AEC — declared config, see echo_noise_null.c */

/* esp-sr AEC backend — IMPLEMENTED BY THE OPTIONAL platform/esp32s3_espsr COMPONENT, which is
 * only in the build when mesh-node is configured with -DOMI_AEC=espsr (it carries the esp-sr
 * dependency; see ../../LICENSE-EXCEPTION.txt for why it is separated). Declared here, not in
 * that component, so callers need no conditional REQUIRES — ESP-IDF's early requirements pass
 * cannot see -D cache vars. Guard every USE with #ifdef OMI_AEC_ESPSR; referencing these
 * without that component in the build is a link error, by design.
 *
 * The factory always returns a usable port: on init failure process() passes the mic through.
 * Callers MUST check _ok() and gate TX on it — passthrough in a shared speaker/mic shell is
 * feedback in the rider's ears, and a serial log is invisible inside a helmet. */
omi_echo_noise_port omi_esp32s3_echo_noise_espsr(void);
bool                omi_esp32s3_echo_noise_espsr_ok(void);

/* Arrival timestamp (esp_timer µs) of the datagram from the last radio receive() — a
 * device-specific measurement hook for soft-TDMA jitter, outside the portable interface. */
#include <stdint.h>
int64_t omi_esp32s3_radio_last_rx_us(void);

/* Cumulative count of frames dropped at the RX queue (full → overflow) — the direct
 * saturation signal for the synthetic multi-stream load sweep. */
uint32_t omi_esp32s3_radio_rx_drops(void);

/* RSSI (dBm) of the datagram from the last radio receive() — device-specific measurement hook
 * feeding the per-talker link stats (omi/link_stats.h). Valid only after a receive() > 0. */
int omi_esp32s3_radio_last_rx_rssi(void);

/* Cumulative I2S RX DMA overflows: mic samples the audio task was too slow to collect, so the
 * driver DISCARDED them. Nonzero means real captured audio is missing from the stream with no
 * seq gap to mark it — an inaudible-to-the-protocol splice that the receiver plays as a click.
 * Device-specific measurement hook, outside the portable omi_audio_port. */
uint32_t omi_esp32s3_audio_rx_ovf(void);

/* Stage-B consumer-link bridge (I2S1 slave RX from the classic-ESP32 A2DP node). Outside the
 * portable omi/ports.h vtable — it is a second, device-specific audio input the playout tick
 * folds into the mesh mix (ducked, PRIO-gated). See bridge_in.c. */
void omi_esp32s3_bridge_start(void);                 /* init I2S1 slave RX + PRIO_IN GPIO (once) */
bool omi_esp32s3_bridge_active(void);                /* PRIO asserted → phone audio is streaming */
int  omi_esp32s3_bridge_read(int16_t *dst, int n);   /* non-blocking frame read; silence-pads underrun */
int  omi_esp32s3_bridge_read_block(int16_t *dst, int n); /* BLOCKING read (bench capture): paces at the master's rate */
int  omi_esp32s3_bridge_read_raw(int16_t *dst, int n);   /* BLOCKING raw read: BOTH I2S slots interleaved (diagnostic) */

/* Selected board target name (OMI_BOARD_NAME), for the boot banner / board identification. */
const char *omi_esp32s3_board_name(void);

#endif /* OMI_PORT_ESP32S3_H */
