# mesh-node — ESP32-S3 firmware

The mesh + audio node. An ESP-IDF app that pulls in the portable `../core` and the S3 port
backends `../platform/esp32s3` as out-of-tree components.

**Status: scaffolding.** It cross-compiles to a real S3 image and lays out the dual-core
split, but the peripheral backends are stubs — see below.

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
cd firmware/mesh-node
idf.py set-target esp32s3
idf.py build
# with a board attached:
idf.py -p /dev/cu.usbmodem* flash monitor   # use the UART/COM USB-C port
```

## What builds now vs. what's stubbed

| Piece | State |
|---|---|
| Portable core (framing, dedup, jitter, beacon, timesync, slotmap, election) | ✅ compiled into the image |
| Clock port (`esp_timer`) | ✅ real |
| **Provisioning portal (SoftAP + captive DNS + HTTP + NVS)** | ✅ real — `main/provisioning.c`, `main/portal.html` |
| Group crypto (PSA PBKDF2 + AES-CCM) | ✅ compiled in — needs `MBEDTLS_PSA_CRYPTO_CONFIG` (`config/omi_mbedtls_config.h`) |
| Opus codec (`78/esp-opus`) | ✅ compiled in |
| Radio port (ESP-NOW) | ⚠️ first-attempt, **unverified** — `radio_espnow.c` |
| Audio port (I2S) | ⚠️ first-attempt, **unverified** — `audio_i2s.c` (INMP441 24-bit caveat noted inline) |
| Echo/noise port (esp-sr AFE) | passthrough — real AFE deferred to the board (see `echo_noise_espsr.c`) |

> ⚠️ "First-attempt, unverified" = written to compile cleanly, but never run on silicon.
> Expect these to need adjustment on the board (that is where they get verified).

`app_main` boots, initializes NVS, and if no binding phrase is stored it launches the
provisioning portal; once configured it reads the clock port, confirms a core module links,
and starts the audio (core 1) + mesh (core 0) tasks as placeholders.

## Provisioning (binding phrase)

On a fresh (unconfigured) node the firmware brings up an **open SoftAP** and a captive portal
to set the binding phrase (see `firmware/security.md` → Provisioning). Hardware test:

1. Flash + boot an unconfigured node.
2. Join the Wi-Fi network **`OpenMeshIntercom-XXXX`** from a phone.
3. The captive page pops (or open `http://192.168.4.1`), enter the phrase, submit.
4. The phrase is stored to NVS and the node reboots **configured**.

> Auto-starting the portal when unconfigured is the **bring-up** trigger. Production gates it
> behind a **long-press of the PTT button** (needs GPIO handling) so a configured node only
> re-enters provisioning deliberately. Either way, an unconfigured node never assumes a
> default phrase — it serves the portal.

## First-flash test plan (tomorrow)

`app_main` boots into two observable smoke tests once configured:
- **mesh_task** broadcasts an `omi_beacon` every second and logs any beacon heard from a peer.
- **audio_task** does a mic → speaker loopback (I2S capture → playback).

Order of bring-up (each step verifies one unverified backend):

1. **Flash + boot** one board (UART/COM USB-C port). Expect the boot logs + the SoftAP
   `OpenMeshIntercom-XXXX`. → confirms toolchain→board + provisioning.
2. **Provision** via the portal (any phrase); it reboots configured. Do the same on board 2
   with the **same phrase**. → confirms NVS + crypto derive (`group derived: uid=...` in logs).
3. **Radio:** with both boards powered (antennas attached!), watch for `heard peer uid=...`
   in each log. → confirms `radio_espnow.c` + the U.FL antenna.
4. **Audio:** wire mic + amp + speaker per `wiring.md`, listen to the loopback. → confirms
   `audio_i2s.c`. If it's **silent or quiet**, the two known INMP441 causes are staged as
   build-time knobs at the top of `../platform/esp32s3/audio_i2s.c` — flip and re-flash:
   - **silent** → `OMI_I2S_SLOT` mono-slot mismatch: try `I2S_STD_SLOT_RIGHT`.
   - **quiet/noisy** → `OMI_I2S_32BIT_MIC 1` (32-bit read + shift); tune `OMI_I2S_MIC_SHIFT`
     (11–16, smaller = louder).

## After the smoke tests
Wire Opus + the mesh coordination (timesync/slots/self-heal) into the tasks over the verified
radio/audio; then the real esp-sr AFE for full-duplex AEC; then the long-press PTT provisioning
trigger. Half-duplex PTT (seq #1) works without AEC.
