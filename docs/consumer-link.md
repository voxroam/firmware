# Consumer link — phone → own-node audio

Your **own** phone's audio (navigation, and optionally calls later) plays through your node,
mixed *locally* with intercom voice. Not shared across riders (nav is position-specific; a flat
mesh has no rider↔passenger pairing). One BT link only: a private phone→own-node A2DP sink.

Everything here is **voice-grade** (nav prompts and call audio are speech, not music), so the
whole path is **16 kHz mono** — the same rate as the intercom. No music fidelity to chase, no
48 kHz stereo, no AVRCP transport controls.

## Two chips (the S3 has no Classic Bluetooth)

A2DP/HFP are **Classic BT**, which the ESP32-S3 lacks (BLE-only). So the phone link lives on a
**classic ESP32-WROOM-32**, which bridges decoded audio to the S3 over I2S:

```
 Phone ──A2DP(Classic BT)──▶ [classic ESP32  consumer-link]
                                A2DP sink → SBC decode → PCM (44.1/48 k stereo)
                                → downmix mono + resample to 16 kHz
                                → I2S MASTER out ─┐   + PRIO line (stream-active) ─┐
                                                  ▼                                ▼
 [ESP32-S3  mesh-node]   I2S1 SLAVE in (bridge)                              PRIO_IN
      → mix phone PCM into the omi_mixer playout, ducked under intercom voice
      → I2S0 DOUT → amp → speaker
```

The phone pre-mixes nav+music before A2DP, so the node sees one "phone audio" stream.

## Bridge pin map / wiring (Stage B)

S3 side is fixed by the board target (`OMI_PIN_BRIDGE_*`); the consumer side is this app's choice.
The consumer chip is I2S **master** (generates BCLK/WS), the S3 is **slave**.

Pins per `hardware/schematics/wiring-devkitc-digital.md` (the authoritative wiring diagram).

| Signal | consumer (classic ESP32) | → | S3 (`board_devkitc_digital.h`) |
|---|---|---|---|
| I2S BCLK | GPIO26 | → | `OMI_PIN_BRIDGE_BCLK` = GPIO2 |
| I2S WS/LRCK | GPIO25 | → | `OMI_PIN_BRIDGE_WS` = GPIO4 |
| I2S data | GPIO27 (DOUT) | → | `OMI_PIN_BRIDGE_DIN` = GPIO5 |
| PRIO (stream active, **active-LOW**) | GPIO22 | → | `OMI_PIN_PRIO_IN` = GPIO10 (pull-up) |
| GND | GND | — | GND (common) |

PRIO is active-LOW so an off/unplugged WROOM reads high on the S3's pulled-up GPIO10 = "no phone
audio" (no false trigger). The consumer chip is I2S **master**; the S3 is **slave**.

## Ducking policy

- **Intercom voice = top priority; it never ducks.** Phone audio ducks under it ~−15 dB
  (not muted), ~50 ms attack / ~300 ms release (smooth, no pumping).
- Nav rides inside the phone stream, so it ducks with it (can't be separated over plain A2DP).
- `PRIO_IN` = "phone audio is streaming" — lets the S3 run bridge-in/duck only when there's audio.

## Phone calls (HFP) — DEFERRED, but reserved

Calls are two-way (you hear the caller *and* your voice goes to the phone), which needs a
**reverse bridge**: S3's **already-AEC'd** mic → consumer → phone (the AEC then also kills call
echo for free). Decided design for when it lands:
- **Private call only** — a call takes you out of the intercom (mic → phone), not a conference.
- **No node call-control / no buttons** (a button-dance is wrong on a manual-clutch bike):
  answer/reject on the phone itself; **no auto-answer**; phone-in-pocket ring = missed (accepted).
- So HFP becomes an **audio-only endpoint** (no call-control UI) — much simpler than typical
  hands-free. **Reserve** the reverse-bridge GPIOs now; build later.

## Toolchain — build against ESP-IDF v5.4.3, NOT the release/v5.4 branch tip

The classic-ESP32 consumer-link **must** be built against a stable **ESP-IDF v5.4.3** tag. A
`release/v5.4` **branch-tip** checkout (v5.4.4-dev, e.g. commit `be916bf9` / toolchain
`esp-14.2.0_20260121`) has a **regression in Bluedroid's A2DP-sink SBC decoder**: it panics
`LoadProhibited` in `FindSyncword` (`external/sbc/decoder/srce/decoder-sbc.c:83`) the instant it
crosses `PREFETCHING → PROCESSING` and decodes the first frame — `sbc_start_frame` is a garbage
pointer. Confirmed **not our code**: the stock `classic_bt/a2dp_sink_stream` example crashes
identically on the branch tip (both an Android phone and macOS as source), and the stock
`classic_bt/a2dp_sink` example runs clean on v5.4.3. Didn't isolate whether the IDF source or the
6-months-newer toolchain build was the culprit (both differ) — v5.4.3 (`esp-14.2.0_20250730`) is
the known-good combination.

Keep this as a **separate IDF clone** so the S3 mesh-node stays on its validated
`~/esp/esp-idf` — two MCUs, two checkouts, no interaction.

```
git clone -b v5.4.3 --depth 1 --recurse-submodules --shallow-submodules \
  https://github.com/espressif/esp-idf.git ~/esp/esp-idf-v5.4.3
~/esp/esp-idf-v5.4.3/install.sh esp32
# per build (python3.12 must be `python3` on PATH — the machine default breaks IDF v5.4):
source ~/esp/esp-idf-v5.4.3/export.sh
cd firmware/consumer-link && rm -rf build sdkconfig && idf.py set-target esp32 build
```

## Build / validation phases

1. **Phase 1 (DONE, NO wiring):** `consumer-link` on the classic ESP32 alone — pair phone (as
   `voxroam`), receive nav/any audio, decode, resample to 16 kHz mono, drive the I2S-out pipeline.
   **Validated 2026-07-13:** `A2DP audio STARTED` → steady `out=… ~16000 Hz eff streaming=1`
   sustained (SBC decode + mono downmix + 44.1k→16k resample + I2S master out + PRIO), no crash.
2. **Phase 2 (wire the 4-wire bridge):** S3 I2S1 bridge-in + mix into playout + duck + PRIO.
   Verify the mixed stream by recording (like the voice demo).
3. **Speaker-gated:** hear nav + intercom mixed acoustically (same gate as the AEC).

## Notes / follow-ups

- Pairing: phase 1 uses SSP "Just Works" + accept (bench). Product needs bonded-only + a pairing
  window (see `security.md`) — a follow-up, not phase 1.
- Resampler: phase 1 uses linear interpolation (fine for voice); upgrade to polyphase if needed.
- AVRCP must be *initialized* even though unused — phones open an AVRCP channel and Bluedroid
  derefs the handlers (NULL-deref panic otherwise). Learned in the `classic-consumer` smoke test.
