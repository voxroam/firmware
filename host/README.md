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
| Master election (staggered by UID) | `core/include/omi/election.h` | ✅ `test_election` | no |
| WAV I/O | `host/wav.c` | — (host only) | no |
| End-to-end pipeline demo | `host/pipeline_demo.c` | run it, listen | no |
| Multi-node mesh sim (sync + slots + self-heal) | `host/mesh_sim.c` | ✅ ctest `mesh_sim` | no |

Run the demos:
- `./firmware/host/build/pipeline_demo [in.wav] [out.wav]` — voice path (16 kHz mono WAV; no
  input = 2 s tone): encode → seal → lossy channel → open → dedup → jitter → decode/conceal.
- `./firmware/host/build/mesh_sim` — clock-sync convergence across N drifting nodes under
  beacon loss + jitter; prints residual error and passes/fails a bound.

## Full-mesh R&D track — steps 1–3 landed in simulation

Clock sync, slot claiming, and self-heal (master failover + slot inheritance + clock re-lock)
all pass in `mesh_sim`. What the sim does NOT yet stress (honest gaps):
- simultaneous multi-node loss, or the master leaving mid-join;
- network partition / two-group merge;
- the brief split-brain window if two nodes promote in the same superframe (the stand-down
  logic handles it but it isn't stress-tested);
- clock **holdover** over long gaps (here the gap is ~1 s and nodes re-lock cleanly).

The next real frontier is **hardware**: implement the ESP32-S3 `ports.h` backends (ESP-NOW,
I2S, esp-sr AEC, esp_timer) and confront the things sim cannot answer — soft-TDMA jitter on
real 802.11, and the real-time CPU budget with audio + AEC + mesh on two cores.

The ESP32-S3 backends (ESP-NOW, I2S, esp-sr AEC, esp_timer) come when boards arrive; they
implement the same `ports.h` interfaces.
