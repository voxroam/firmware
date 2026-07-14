# Hardware smoke tests

Standalone ESP-IDF apps that verify parts `tools/incoming-inspect.sh` cannot: external PSRAM,
the 2.4 GHz radio, the Bluetooth-Classic/A2DP path, and the I2S mic front-end. They are
deliberately independent of `core/` and `platform/` — pure silicon/peripheral bring-up.

Run `incoming-inspect.sh` first (chip identity, flash, eFuses). Then flash the matching
smoke test below.

| App | Chip | Verifies |
|-----|------|----------|
| `s3-node/` | ESP32-S3 (N16R8) | octal PSRAM alloc + R/W, WiFi scan, ESP-NOW init/broadcast |
| `classic-consumer/` | ESP32 classic | BT-Classic controller, A2DP sink, inquiry, live phone stream |
| `mic-check/` | ESP32-S3 | INMP441 I2S capture — live level meter, tunes the `OMI_I2S_*` knobs |

Each prints structured `[PASS]`/`[FAIL]`/`[INFO]`/`[WARN]` lines and a final `[VERDICT]`.

## Prerequisites

ESP-IDF v5.4 with **Python 3.12** on PATH (the machine default 3.14 breaks IDF).

The two chips use **different IDF checkouts** — do not share one:

```bash
# S3 apps (s3-node, mic-check)
. $HOME/esp/esp-idf/export.sh          # release/v5.4 branch tip

# classic ESP32 (classic-consumer) — must be the v5.4.3 tag, see below
. $HOME/esp/esp-idf-v5.4.3/export.sh
```

The branch-tip clone (`~/esp/esp-idf`) has an A2DP-sink regression, so building
`classic-consumer` against it reproduces the decoder crash described under classic-consumer.

The serial port name varies per board/reconnect on macOS — let `idf.py` auto-detect it
(omit `-p`), or find it by diffing `ls /dev/cu.*` before/after plugging in.

## s3-node (ESP32-S3 mesh node)

```bash
cd s3-node
idf.py set-target esp32s3
idf.py build flash monitor        # Ctrl-] to exit monitor
```

Expected on a good N16R8 board:

```
[INFO] PSRAM detected: 8388608 bytes (8.00 MB)
[PASS] PSRAM 1 MB write/read verify
[PASS] 2.4 GHz radio scan completed (TX probe + RX beacon)
[INFO] scan found N AP(s)
[PASS] ESP-NOW init
[PASS] ESP-NOW broadcast enqueued ...
[VERDICT] PASS (0 failure(s))
```

If PSRAM is not initialized the board is not an R8 variant (or the octal PSRAM is faulty).
0 APs found is only a warning — retry near a known network before suspecting the RX path.

## classic-consumer (ESP32 A2DP sink)

```bash
cd classic-consumer
idf.py set-target esp32
idf.py build flash monitor
```

After boot it becomes discoverable as **`Voxroam-Consumer-Test`**. On your phone: pair to it,
then play any audio. Watch for:

```
[PASS] BT controller enabled (Classic BR/EDR)
[PASS] Bluedroid stack enabled
[PASS] A2DP sink initialized
[INFO] discoverable as "Voxroam-Consumer-Test" ...
[PASS] A2DP connected
[PASS] A2DP stream: audio data flowing from phone (end-to-end BT-Classic OK)
```

No I2S/DAC/amp wiring is needed — received audio is counted, not played. Pairing is
auto-accepted (Just Works); that is a bench-test convenience only, not product behavior.
If your classic dev board is not 4 MB flash, edit `CONFIG_ESPTOOLPY_FLASHSIZE_*` in
`sdkconfig.defaults`.

### Resolved — SBC decode crash on audio start (build against v5.4.3)

Observed 2026-07-12: pairing, A2DP connect, AVRCP connect, SBC negotiation and
`A2DP audio state=STARTED` all succeed, then the BT stack panics `LoadProhibited` in
`FindSyncword` (`decoder-sbc.c:83`) as it decodes the first frame.

**Cause:** an ESP-IDF `release/v5.4` **branch-tip (v5.4.4-dev) regression** in Bluedroid's
A2DP-sink SBC decoder — **not our code**. The stock `classic_bt/a2dp_sink_stream` example
crashes identically on the branch tip, and the stock example runs clean on v5.4.3. Filed
upstream as [espressif/esp-idf#18835](https://github.com/espressif/esp-idf/issues/18835).

**Fix:** build the classic side against the **v5.4.3** tag in its own clone
(`~/esp/esp-idf-v5.4.3`), keeping the S3 on `~/esp/esp-idf`. Setup and the full analysis are in
`../../docs/consumer-link.md` → Toolchain. The `[PASS] A2DP stream` line cannot pass under the
branch tip.

## mic-check (INMP441 I2S capture)

Validates the mic input path alone — no amp or speaker needed. Wire the mic to the S3 with
F-F jumpers (both have male headers, no board required):

| INMP441 | → | ESP32-S3 |
|---------|---|----------|
| VDD | → | 3V3 |
| GND | → | GND |
| L/R | → | GND (ties L/R low = LEFT channel) |
| SCK | → | GPIO42 |
| WS  | → | GPIO41 |
| SD  | → | GPIO21 |

```bash
cd mic-check
idf.py set-target esp32s3
idf.py build flash monitor
```

Tap or talk at the mic; the bar and `peak`/`rms` should jump:

```
[INFO] mode=16-bit slot=LEFT shift=13
[LVL] |........................................| peak=   40 rms=   12 dc=    -3   <- quiet
[LVL] |############............................| peak= 4800 rms= 1600 dc=    -2   <- tapping
[PASS] mic signal detected (peak=4800) — INMP441 capture path works
```

Tuning (the three knobs at the top of `main/app_main.c` mirror
`../../platform/esp32s3/audio_i2s.c` — set the winning values there too):
- **Dead 0 with sound present** → `OMI_I2S_SLOT` mono-slot mismatch: flip to `I2S_STD_SLOT_RIGHT`.
- **Registers but very quiet / noisy** → `OMI_I2S_32BIT_MIC 1` (32-bit read + shift), then tune
  `OMI_I2S_MIC_SHIFT` (11–16, smaller = louder).
- **Nonzero `dc` that never moves** → wiring/clock issue; recheck SCK/WS/SD and GND.
