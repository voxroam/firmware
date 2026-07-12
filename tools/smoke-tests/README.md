# Hardware smoke tests

Two standalone ESP-IDF apps that verify the parts `tools/incoming-inspect.sh` cannot:
external PSRAM, the 2.4 GHz radio, and the Bluetooth-Classic/A2DP path. They are
deliberately independent of `core/` and `platform/` — pure silicon bring-up, run once per
board before flashing real firmware.

Run `incoming-inspect.sh` first (chip identity, flash, eFuses). Then flash the matching
smoke test below.

| App | Chip | Verifies |
|-----|------|----------|
| `s3-node/` | ESP32-S3 (N16R8) | octal PSRAM alloc + R/W, WiFi scan, ESP-NOW init/broadcast |
| `classic-consumer/` | ESP32 classic | BT-Classic controller, A2DP sink, inquiry, live phone stream |

Each prints structured `[PASS]`/`[FAIL]`/`[INFO]`/`[WARN]` lines and a final `[VERDICT]`.

## Prerequrisites

ESP-IDF v5.4 with **Python 3.12** on PATH (the machine default 3.14 breaks IDF):

```bash
. $HOME/esp/esp-idf/export.sh
```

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

After boot it becomes discoverable as **`OMI-CONSUMER-TEST`**. On your phone: pair to it,
then play any audio. Watch for:

```
[PASS] BT controller enabled (Classic BR/EDR)
[PASS] Bluedroid stack enabled
[PASS] A2DP sink initialized
[INFO] discoverable as "OMI-CONSUMER-TEST" ...
[PASS] A2DP connected
[PASS] A2DP stream: audio data flowing from phone (end-to-end BT-Classic OK)
```

No I2S/DAC/amp wiring is needed — received audio is counted, not played. Pairing is
auto-accepted (Just Works); that is a bench-test convenience only, not product behavior.
If your classic dev board is not 4 MB flash, edit `CONFIG_ESPTOOLPY_FLASHSIZE_*` in
`sdkconfig.defaults`.

### Known issue (deferred) — SBC decode crash on audio start

Verified 2026-07-12 on ESP32 rev v1.0 (BT MAC 30:ae:a4:df:20:9e): pairing, A2DP connect,
AVRCP connect, codec (SBC) negotiation, and `A2DP audio state=STARTED` all succeed — so the
**BT-Classic radio + A2DP link are hardware-verified**. But the moment PCM should flow, the
BT stack panics inside its own SBC decoder:

```
Guru Meditation Error: LoadProhibited
FindSyncword                     decoder-sbc.c:83
OI_CODEC_SBC_DecodeFrame         decoder-sbc.c:252
btc_a2dp_sink_handle_inc_media   btc_a2dp_sink.c:573
osi_thread_generic_event_handler thread.c:433
```

The faulting address is a saved return address used as a data pointer → stack overflow in the
Bluedroid task that runs the media handler (SBC decode is stack-heavy). `CONFIG_BT_BTC_TASK_STACK_SIZE`
is the default **3072**, too small for the sink decode path.

**Candidate fix (untested):** raise `CONFIG_BT_BTC_TASK_STACK_SIZE` (try 6144–8192) in
`sdkconfig.defaults`; if it still panics, confirm which osi-thread stack the decoder runs on in
`btc_a2dp_sink.c` and size that. This is a test-app config bug only — **not** a hardware fault;
it does not block hardware acceptance. The `[PASS] A2DP stream` line is the only check that
depends on the fix.
