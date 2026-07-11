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
| Sync beacon format | `core/src/beacon.c` | ✅ `test_timesync` | no |
| Clock discipline (EMA) | `core/src/timesync.c` | ✅ `test_timesync` | no |
| TDMA slot map (master-arbitrated) | `core/src/slotmap.c` | ✅ `test_slotmap` | no |
| WAV I/O | `host/wav.c` | — (host only) | no |
| End-to-end pipeline demo | `host/pipeline_demo.c` | run it, listen | no |
| Multi-node mesh simulator | `host/mesh_sim.c` | ✅ ctest `mesh_sim` | no |

Run the demos:
- `./firmware/host/build/pipeline_demo [in.wav] [out.wav]` — voice path (16 kHz mono WAV; no
  input = 2 s tone): encode → seal → lossy channel → open → dedup → jitter → decode/conceal.
- `./firmware/host/build/mesh_sim` — clock-sync convergence across N drifting nodes under
  beacon loss + jitter; prints residual error and passes/fails a bound.

## Next increments (full-mesh R&D track, host, still no hardware)

Clock sync (step 1) and slot claiming (step 2) are landed. Remaining on the simulator:
- **Self-heal (step 3)** — master-failover election (lowest present UID takes over), clock
  holdover across the gap, node drop/rejoin. The crown-jewel, highest-risk piece.

The ESP32-S3 backends (ESP-NOW, I2S, esp-sr AEC, esp_timer) come when boards arrive; they
implement the same `ports.h` interfaces.
