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
| Opus codec (`78/esp-opus`) | ✅ compiled in — links once the audio path calls it |
| Radio port (ESP-NOW) | ⛔ stub — `platform/esp32s3/radio_espnow.c` |
| Audio port (I2S) | ⛔ stub — `audio_i2s.c` |
| Echo/noise port (esp-sr AFE) | ⛔ stub — `echo_noise_espsr.c` |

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

## Next (with the board)
The entire portable core (framing, mesh coordination, Opus, crypto) now compiles into the
image; what remains is hardware. Fill the port stubs and verify on silicon — ESP-NOW radio
first (2-node link), then I2S audio (wire in `opus_codec`), then esp-sr AEC. Add the
long-press PTT trigger for production provisioning.
