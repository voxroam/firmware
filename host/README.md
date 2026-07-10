# Host build (laptop, no ESP32)

Builds and tests the portable `core/` on a development machine, so protocol/audio logic can
be developed and validated before hardware — and in CI. See `firmware/README.md` → Build
sequencing.

## Toolchain (macOS)

Installed via Homebrew / Xcode Command Line Tools:

- clang, CMake ≥ 3.20, Ninja
- pkg-config, libopus (for the audio pipeline, added in the next increment)

```
brew install cmake ninja pkg-config opus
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

## Next increments (host, still no hardware)

- Opus encode/decode wired to `libopus`, jitter buffer, packet-loss concealment
- WAV audio port + in-memory sim radio port → run a clip through
  encode → framing → lossy channel → decode → conceal → WAV out, and listen
- Group formation (phrase → UID → AES key) + AEAD, via mbedTLS on host

The ESP32-S3 backends (ESP-NOW, I2S, esp-sr AEC, esp_timer) come when boards arrive; they
implement the same `ports.h` interfaces.
