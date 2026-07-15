# Board bring-up checklist

Per-board bench procedure from box to "ready for mesh firmware". Same flow for every board —
change `--expect` / `--label` and the smoke-test target. Copy this list per board (2–8 nodes).

`incoming-inspect.sh` is **non-destructive — it does not flash**. Flashing happens only in the
smoke-test step. A PASS from the inspect script means "alive and honestly labelled"; it does
**not** verify PSRAM or the radio — that is what the smoke test is for.

Related: `smoke-tests/README.md` (test details), `../mesh-node/README.md` (build/flash env).

## 0 — Prep (once per session)

- [ ] **Antenna on first.** Plug a **2.4 GHz U.FL T-dipole** into the WROOM-1U IPEX socket
      before powering. Required for the radio to work at all, and for valid RSSI in the smoke
      test. (Steps 1–3 don't transmit, but plug it now so it isn't forgotten.)
- [ ] Python 3.12 on PATH + source the IDF for the chip you are bringing up (needed for the
      smoke-test flash; the inspect script locates esptool itself):
  ```sh
  export PATH="/opt/homebrew/opt/python@3.12/libexec/bin:$PATH"

  # S3 boards:
  . $HOME/esp/esp-idf/export.sh          # expect: ESP-IDF v5.4.4-dev (release/v5.4 tip)

  # classic ESP32 boards:
  . $HOME/esp/esp-idf-v5.4.3/export.sh   # expect: ESP-IDF v5.4.3
  ```
  The v5.4.4-dev branch tip has an A2DP-sink SBC decoder regression, so step 4's classic pass
  criterion (`[PASS] A2DP stream`) **cannot pass under it** — the classic branch must use
  v5.4.3 (`../docs/consumer-link.md` → Toolchain).

## 1 — Physical inspection (before USB)

- [ ] Module marking matches the expected chip (`ESP32-S3 … N16R8`, or `ESP32` for the classic).
- [ ] No bent header pins, no solder bridges, USB-C ports intact.
- [ ] Note which USB-C you use: `USB-OTG` (native) vs `COM` (UART bridge).

## 2 — Enumerate (plug in)

macOS device name varies per board/reconnect — detect, never assume:
```sh
ls /dev/cu.* > /tmp/before.txt
# plug board in (COM / UART port)
ls /dev/cu.* > /tmp/after.txt
comm -13 /tmp/before.txt /tmp/after.txt   # new line = your board
```
- [ ] A device appears. If not: charge-only cable, wrong port, or DOA — stop and fix.

## 3 — Non-destructive inspection

```sh
cd tools
./incoming-inspect.sh --expect s3 --label node-1        # classic: --expect classic --label consumer-a
```
Add `--port /dev/cu.XXXX` only if it reports more than one candidate.

Checks, in order:
- [ ] **chip identity** — type, silicon revision, base MAC (record the MAC)
- [ ] **flash geometry** — size matches what you paid for (16 MB on N16R8)
- [ ] **eFuse** — secure-boot NOT burned, flash-encryption NOT enabled
      (either burned ⇒ not a virgin part ⇒ FAIL)
- [ ] **64 KB flash read-back** — flash bus / read path OK
- [ ] Read `[VERDICT]`: **PASS** = proceed. **FAIL** = fix / RMA first.
- [ ] (Optional, destructive) `--flash-rw-test` also writes/verifies a scratch sector at 0x100000.

Auto-logged to `inspection-logs/<MAC>-<ts>.log` + a row in `inspection-log.csv`
(both gitignored — they hold device MACs).

## 4 — Smoke test (the flashing step)

```sh
cd smoke-tests/s3-node                 # classic: cd smoke-tests/classic-consumer
idf.py set-target esp32s3              # classic: set-target esp32
idf.py build flash monitor            # Ctrl-] to exit monitor
```
The S3's **native USB is dead on the bench boards** — flash over the **external FTDI**. Auto-reset
works once the jumper GND returns are right; if download mode still can't be entered, hold
**BOOT**, tap **RST**, release BOOT, retry.

> The board switches to USB power when a cable is plugged in, which starves a 5 V-pin feed. To
> monitor a board that is **externally powered**, use a **data-only cable**.

**S3 pass criteria** (serial):
- [ ] `[PASS] PSRAM 1 MB write/read verify` and `PSRAM detected: 8.00 MB`
- [ ] `[PASS] 2.4 GHz radio scan completed` with `found N AP(s)` (N > 0, dipole attached)
- [ ] `[PASS] ESP-NOW init` + broadcast enqueued
- [ ] `[VERDICT] PASS (0 failure(s))`

**Classic pass criteria** (serial):
- [ ] `BT controller enabled` → `Bluedroid enabled` → `A2DP sink initialized`
- [ ] discoverable as `Voxroam-Consumer-Test`
- [ ] pair phone + play audio → `[PASS] A2DP stream: audio data flowing`

## 5 — Record & move on

- [ ] Label the board physically with node number + MAC.
- [ ] Confirm the CSV row exists for this board.
- [ ] Verified silicon → ready for `../mesh-node` (the real mesh firmware).

---

**Three commands that matter:**
```sh
./incoming-inspect.sh --expect s3 --label node-1    # inspect (no flash)
idf.py build flash monitor                          # smoke test (flashes)
./board-id.sh                                       # which board + which build (no boot)
```

## Which board is this?

The kits are wired identically and **cannot be told apart by looking**. Identify by MAC, and
check the firmware build at the same time — neither needs the app to run:

```sh
./board-id.sh                  # or --port /dev/cu.XXXX if several are attached
# mac=3c:0f:02:d7:ca:d0  fw=c60a06f  project=mesh-node
```

It reads the MAC and the `esp_app_desc_t` straight from flash (app offset from
`../mesh-node/partitions.csv`), so it works on a crash-looping board and needs no reset — the
boot banner prints the same version but only at boot, which a running node has long passed.
`fw` is `git describe`; a **`-dirty`** suffix means the image carries uncommitted changes and is
not reproducible from git alone. `elf_sha` distinguishes two images that share a git hash.

> **Duplicate FTDI serials.** Both adapters report `A5069RR4`, so macOS creates only ONE
> `/dev/cu.usbserial-A5069RR4` when both are plugged — and it binds to whichever enumerated
> first. The other board is then invisible, and a flash silently hits the wrong node. Attach
> **one S3 at a time**, and run `board-id.sh` to confirm which one you have before flashing.
