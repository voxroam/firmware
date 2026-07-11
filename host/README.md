# Host build (laptop, no ESP32)

Builds and tests the portable `core/` on a development machine, so protocol/audio logic can
be developed and validated before hardware — and in CI. See `firmware/README.md` → Build
sequencing.

## Toolchain (macOS)

Installed via Homebrew / Xcode Command Line Tools:

- clang, CMake ≥ 3.20, Ninja
- pkg-config, libopus (audio), mbedtls 4.x / PSA Crypto (auth + encryption)

```
brew install cmake ninja pkg-config opus mbedtls
xcode-select --install   # if clang is missing
```

## Build & test

```
cmake -S firmware/host -B firmware/host/build -G Ninja
cmake --build firmware/host/build
ctest --test-dir firmware/host/build --output-on-failure
```

## What's here now

| Unit | Source | Host-testable | Needs hardware |
|---|---|---|---|
| Port interfaces (HAL) | `core/include/omi/ports.h` | — (interface only) | backends do |
| Voice frame wire format | `core/src/voice_frame.c` | ✅ `test_voice_frame` | no |
| Sequence dedup / anti-replay | `core/src/dedup.c` | ✅ `test_dedup` | no |
| Opus codec + PLC | `core/src/opus_codec.c` | ✅ `test_opus_codec` | no |
| Jitter buffer | `core/src/jitter_buffer.c` | ✅ `test_jitter_buffer` | no |
| Group key + AEAD (PSA) | `core/src/crypto.c` | ✅ `test_crypto` | no |
| WAV I/O | `host/wav.c` | — (host only) | no |
| End-to-end pipeline demo | `host/pipeline_demo.c` | run it, listen | no |

Run the demo: `./firmware/host/build/pipeline_demo [in.wav] [out.wav]` (16 kHz mono WAV; no
input = 2 s tone). It runs encode → seal → lossy channel → open → dedup → jitter →
decode/conceal → WAV, with reproducible loss.

## Next increments (host, still no hardware)

- Multi-node mesh simulator (the full-mesh R&D track): clock sync → slots → self-heal,
  stress-tested with node drops and beacon failover — reuses the channel sim.

The ESP32-S3 backends (ESP-NOW, I2S, esp-sr AEC, esp_timer) come when boards arrive; they
implement the same `ports.h` interfaces.
