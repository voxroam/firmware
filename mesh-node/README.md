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
| Radio port (ESP-NOW) | ⛔ stub — `platform/esp32s3/radio_espnow.c` |
| Audio port (I2S) | ⛔ stub — `audio_i2s.c` |
| Echo/noise port (esp-sr AFE) | ⛔ stub — `echo_noise_espsr.c` |
| Opus codec, group crypto | ⛔ not yet in the on-target core build (need a libopus managed component / PSA config) |

`app_main` boots, reads the clock port, confirms a core module links, and starts the
audio (core 1) + mesh (core 0) tasks as placeholders.

## Next (with the board)
Fill the stubs and verify on silicon — ESP-NOW radio first (2-node link), then I2S audio,
then esp-sr AEC. Add the libopus managed component + enable PSA (PBKDF2/CCM) in mbedtls to
pull `opus_codec.c` and `crypto.c` into the on-target build.
