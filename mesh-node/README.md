# mesh-node — ESP32-S3 firmware

The mesh + audio node. An ESP-IDF app that pulls in the portable `../core` and the S3 port
backends `../platform/esp32s3` as out-of-tree components.

## Status

Validated on hardware:

- **Full-duplex Opus voice over ESP-NOW**, open-mic (no PTT), AES-CCM sealed, **50.0 fps
  sustained** with `conceal=0` — i.e. the 20 ms deadline is met, verified by the loop blocking on
  the I2S clock rather than by frame count alone. The long-standing ~48 fps (~4% deadline miss)
  was **Opus encode at complexity 5 costing ~10.2 ms/frame**, a term missing from the budget; it
  starved the I2S TX DMA into repeating buffers, which was the audible "crackle". Encode is now
  **complexity 0** (~5.6 ms) — a real quality trade, and only ~2 ms of slack remains.
  See `../docs/aec.md` → The missing term.
- **Multi-talker mixer** — one jitter buffer + one Opus decoder per remote originator, summed
  per playout tick (`../core/src/mixer.c`).
- **esp-sr AEC runs live** on **core 0** (`aec_task`), ~7.6 ms/frame inline → **20 µs** on the
  audio core. *Runs* is not *works* — see Broken, below.
- **8-node CPU load** — 7 decoded talkers at 50.0 fps, `con<1%` (`-DSYNTH_LOAD=1`, `../docs/aec.md`
  → 8 nodes — MEASURED).
- **Reconnect across a peer reboot** — the peer restarts alone, voice returns by itself.
- **Per-boot session id** in the voice frame — also closes an AES-CCM nonce reuse across reboots.
- Provisioning portal, group crypto derive, ESP-NOW radio port, I2S audio in/out, `esp_timer`
  clock port.
- Phone consumer-link bridge (classic ESP32 → I2S → S3), steady 16 kHz.

Works, but rough — usable, not finished:

- **Phone-audio ducking.** Validated 2026-07-15 (ducks to 17% on speech, releases to 100% in
  silence) after a real bug: the gate was `dn > 0` ("a packet arrived"), which in an **open-mic**
  mesh is true forever, so the duck sat pinned at the floor whenever any peer was merely powered.
  Now gated on measured voice energy (`voice_active()`).
  **The release/return timing is ROUGH and needs much manual tuning.** Music swells back between
  phrases: a full return needs ~600 ms of quiet (`VAD_HANG` ~300 ms + the ~300 ms release ramp),
  so ordinary sentence gaps re-open it and it can pump. Tuning `VAD_HANG` / `DUCK_RELEASE` /
  `VAD_ON_MS2` is **iterative subjective work** — many passes of listen-tweak-reflash with real
  speech and real music. Nobody has done that yet; the current constants are first-fit values
  derived from measured levels, not from listening.
  Also: an energy gate ducks for **anything** loud — wind, a cough, a helmet knock. The correct
  design carries a **source-side VAD in the frame** (and stops transmitting silence, saving
  airtime). Wire-format change, unbuilt.
- **Speaker output is quiet.** `OMI_LIM_CEIL` is −23.5 dBFS because the 5 V rail sags under the
  amp; the ceiling is a workaround, not a target. A bulk cap fixes switching ripple, not sustained
  sag; meter the rail at the amp under dense audio to tell which this is (hardware repo,
  `schematics/devkitc-digital/bom.md`), fix the feed accordingly, then re-tune
  `OMI_LIM_CEIL`/`KNEE`/`OMI_SPK_GAIN_Q15`.
- **+20 ms TX latency** from the AEC pipeline — the price of the 8-node CPU budget.
- **The shipping codec setting is not the one that sounds best.** A blind A/B with a controlled
  source (2026-07-16) found **complexity 5 audibly better**; complexity 0 is *"rather sharp"*. We
  ship 0 because 2–8 nodes is a locked constraint and 5 (~11.8 ms encode) only fits 2–4 nodes.
  Build `-DOPUS_COMPLEXITY=5` for a 2–4 node unit; the node prints its setting at boot. Escaping
  the trade means moving the mixer to core 0 as well — measure with `-DSYNTH_LOAD=1` k=7
  (`../docs/aec.md` → The complexity trade).

Broken / not validated — do not read these as done:

- **The AEC does not cancel real acoustic echo.** First real-echo test, 2026-07-15: with a mic in
  front of a speaker, a talker hears themselves return via the far node. Every ~50 dB ERLE number
  in this repo is against **simulated** echo (`../tools/aec/echo_sim.c`), which feeds the
  reference **perfectly aligned** and so cannot catch this. Leading suspect: **reference/echo time
  misalignment** — `ref` is the frame just written to I2S, but the playback DMA buffers it ~90 ms
  before the speaker emits it, while esp-sr runs `filter_length=2` (tail of tens of ms), so the
  echo lands outside the filter and nothing cancels. **Needs a dedicated debugging session:**
  measure the true round-trip delay (click out, capture mic, count samples), then delay `ref` to
  match or cut the DMA depth. Until then, **full-duplex open-mic in a shared shell will howl.**
- Timesync / slots / self-heal pass in host simulation (`../host/mesh_sim.c`); they are not yet
  wired into the on-device mesh task, which broadcasts beacons for peer presence only.
- **8 real boards** — the CPU load is proven; channel behaviour, relay and self-heal at that size
  are not (needs 4+ boards, `../docs/tdma-jitter.md`).

## Build (macOS)

ESP-IDF v5.4, target `esp32s3`.

> **Python gotcha:** ESP-IDF v5.4 does not support Python 3.14. Install `python@3.12` and put
> it first on `PATH` before sourcing `export.sh`, or the env picks the wrong (nonexistent)
> venv name. This is a one-time setup issue.

```sh
# one-time: install ESP-IDF under ~/esp with a 3.12 toolchain venv
brew install python@3.12
git clone -b release/v5.4 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
python3.12 ~/esp/esp-idf/tools/idf_tools.py install --targets=esp32s3
python3.12 ~/esp/esp-idf/tools/idf_tools.py install-python-env

# each session: activate with 3.12 first on PATH
export PATH="/opt/homebrew/opt/python@3.12/libexec/bin:$PATH"
export IDF_PATH="$HOME/esp/esp-idf"
. "$IDF_PATH/export.sh"

# build
cd mesh-node
idf.py set-target esp32s3
idf.py build
```

### Echo/noise backend — `-DOMI_AEC`

```sh
idf.py -DOMI_AEC=espsr build   # default — Espressif esp-sr bare AEC
idf.py -DOMI_AEC=none  build   # no canceller linked at all
```

Two things ride on this, so it is an explicit choice with a stated default and no guessing —
an unrecognised value is a hard CMake error, not a fallback:

| | `espsr` (default) | `none` |
|---|---|---|
| **Feedback** | canceller runs; if init fails, **voice TX is gated** rather than sending un-cancelled mic audio | **nothing cancels.** Full-duplex open-mic with speaker + mic in one shell **will feed back** |
| **Correct for** | the default helmet build | PTT/half-duplex, or physically separated mic and speaker (car install, open-face + earbuds) |
| **Licensing** | links `esp-sr`, whose "ESPRESSIF MIT License" is field-of-use limited and GPLv3-incompatible → relies on [`../LICENSE-EXCEPTION.txt`](../LICENSE-EXCEPTION.txt) | links **no** `esp-sr` → needs no exception |

`none` is a *declared configuration*, not a degraded mode. The split is structural: the esp-sr
backend is its own component (`../platform/esp32s3_espsr`), so `none` never adds that directory
and never resolves the dependency. Verified 2026-07-14 by building both — `espsr` image carries
4 esp-sr `aec_*` symbols, `none` carries **0** and `espressif__esp-sr` is absent from its
component list (56 KB smaller).

### Flashing

The S3's **native USB is dead on both bench boards** — flashing goes through an **external FTDI
adapter**, never `/dev/cu.usbmodem*`. Auto-reset works once the jumper GND returns are right.

The device name varies per board/reconnect — detect it, never hardcode it (same method as
`../tools/BRINGUP-CHECKLIST.md` → Enumerate):

```sh
ls /dev/cu.* > /tmp/before.txt
# plug the FTDI in
ls /dev/cu.* > /tmp/after.txt
comm -13 /tmp/before.txt /tmp/after.txt   # new line = your adapter

idf.py -p /dev/cu.usbserial-XXXXXXXX flash monitor
```

> Both bench FTDIs share the serial `A5069RR4`, so they enumerate to the same device name —
> **only one S3 can be attached to the Mac at a time**. Flash board A, unplug it, then flash
> board B.
>
> The board switches to USB power when a cable is plugged in, which starves a 5 V-pin feed. When
> the board is externally powered, monitor over a **data-only cable**.

## Ports and core modules

| Piece | State |
|---|---|
| Portable core (framing, dedup, jitter, **mixer**, beacon, timesync, slotmap, election) | ✅ compiled into the image |
| Clock port (`esp_timer`) | ✅ real |
| **Provisioning portal (SoftAP + captive DNS + HTTP + NVS)** | ✅ real — `main/provisioning.c`, `main/portal.html` |
| Group crypto (PSA PBKDF2 + AES-CCM) | ✅ real — needs `MBEDTLS_PSA_CRYPTO_CONFIG` (`config/omi_mbedtls_config.h`) |
| Opus codec (`78/esp-opus`) | ✅ real — in the voice path |
| Radio port (ESP-NOW) | ✅ validated — `radio_espnow.c` |
| Audio port (I2S) | ✅ validated — `audio_i2s.c` (INMP441 24-bit caveat noted inline) |
| Echo/noise port (esp-sr **bare AEC**, `esp_aec.h`) | ✅ real, live in the voice path — `echo_noise_espsr.c` |

> The shipping canceller is the **bare AEC** (`aec_create`/`aec_process`) — echo cancellation
> only, **no AGC and no noise suppression**. The AFE-wrapped `esp_afe_aec.h` crashed on create
> and was rejected; the full AFE (which would add WebRTC NS) needs feed and fetch on separate
> tasks and is not in the real-time path. See `../docs/aec.md` → esp-sr integration.

`app_main` boots, initializes NVS, and if no binding phrase is stored it launches the
provisioning portal. Once configured it runs (see `main/app_main.c`):

- **TX (core 1):** I2S capture → AEC → Opus encode → AES-CCM seal → voice frame → ESP-NOW broadcast.
- **RX (core 1):** ESP-NOW receive → frame decode → AES-CCM open → dedup → mixer (per-talker
  jitter buffer + decoder); playout ticks the mixer → decode/PLC + sum → I2S. The played frame
  becomes the next frame's AEC reference.
- **Mesh (core 0):** beacon broadcast for peer presence.

## Provisioning (binding phrase)

On a fresh (unconfigured) node the firmware brings up an **open SoftAP** and a captive portal
to set the binding phrase (see `../security.md` → Provisioning). Hardware test:

1. Flash + boot an unconfigured node.
2. Join the Wi-Fi network **`Voxroam-XXXX`** from a phone.
3. The captive page pops (or open `http://192.168.4.1`), enter the phrase, submit.
4. The phrase is stored to NVS and the node reboots **configured**.

> Auto-starting the portal when unconfigured is the **bring-up** trigger. Production gates it
> behind a **long-press of the PTT button** (needs GPIO handling) so a configured node only
> re-enters provisioning deliberately. Either way, an unconfigured node never assumes a
> default phrase — it serves the portal.

## Bring-up record

1. **Flash + boot** — confirmed toolchain → board + provisioning (SoftAP `Voxroam-XXXX`).
2. **Provision** both boards with the **same phrase** → NVS + crypto derive
   (`group derived: uid=...` in logs). Only one S3 can be attached at a time (shared FTDI
   serial), so provision one, unplug, then the other.
3. **Radio** — `heard peer uid=...` in each log; confirms `radio_espnow.c` + the U.FL dipole.
4. **Audio input** — **verified 2026-07-12** with both INMP441 mics via
   `../tools/smoke-tests/mic-check` (live level meter, no amp/speaker needed). The validated
   capture pipeline (32-bit read → DC-block → gain → clamp) is in `../platform/esp32s3/audio_i2s.c`;
   tune `OMI_I2S_SLOT` (dead-silent ⇒ `I2S_STD_SLOT_RIGHT`) and `OMI_MIC_GAIN` (smaller = louder).
5. **Voice** — full-duplex Opus over ESP-NOW with the mixer and AEC live, 50.0 fps
   (`diag: loops=250` per 5 s window, `cap=` blocking — see `../docs/aec.md`).

## Next

- Real acoustic sign-off for the AEC (speaker in a representative shell) — the open gate.
- Wire timesync / slots / self-heal (passing in `../host/mesh_sim.c`) into the mesh task.
- Move the AEC to core 0 for multi-talker headroom (`../docs/aec.md` → Honest limits).
- Long-press PTT as the provisioning trigger, replacing the auto-portal bring-up trigger.
