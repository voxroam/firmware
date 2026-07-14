# Acoustic echo cancellation (AEC)

Speaker and mic share one helmet shell, so the far-end audio played to the speaker leaks into
the mic. Left in, that leak is transmitted back and the remote rider hears themselves echo.
Each node cancels the leak from its own mic using the reference (the signal it sent to its
speaker). AEC is **mandatory** for open-mic full duplex — without it the shared shell howls.

## Pre-hardware development

The canceller was developed and measured against a **software-simulated** echo, before any
speaker was wired (`tools/aec/echo_sim.c`): bulk delay + a decaying enclosure impulse
response + cheap-transducer band-coloring + a soft-clip nonlinearity. Reference material and an
audible demo are in `tools/aec/samples/`. **Honest limit:** the sim reproduces a
linear path + a memoryless nonlinearity, not the real enclosure's impulse response, resonances,
structural coupling, or real speaker distortion. It de-risks *integration and convergence*, not
helmet sign-off.

## esp-sr integration

`espressif/esp-sr` (2.4.6 on IDF 5.4) provides the canceller. Two APIs were tried:

- **`esp_afe_aec.h`** (the AFE-wrapped AEC, `afe_aec_create`/`afe_aec_process`) — **crashed**:
  `assert xQueueSemaphoreTake ... uxItemSize == 0` on create. The AFE wrapper stands up its own
  task/sync machinery that misbehaves when driven synchronously outside a full AFE pipeline.
- **`esp_aec.h`** (the bare canceller, `aec_create`/`aec_process`) — **works**. Pure DSP, no
  task wrapper, separate mic/ref arrays, maps directly onto the `omi_echo_noise_port` contract.
  `aec_create(16000, filter_length=4, ch=1, AEC_MODE_VOIP_HIGH_PERF)`, chunk = **256 samples
  (16 ms)**. Buffers must be 16-aligned (`heap_caps_aligned_alloc`). Runs in its own large-stack
  task (the DSP is heavy).

Build the on-device bench with `idf.py -DAEC_TEST=1 build` (`mesh-node/main/aec_test.c`): it
generates a broadband reference, runs it through `echo_sim`, feeds (mic, ref) to `aec_process`,
and reports ERLE (echo return loss enhancement = dB the echo is reduced).

## Result — SIMULATED echo (2026-07-13)

ERLE against **simulated** echo (`tools/aec/echo_sim.c`) — **never validated against real
acoustic echo**. These are not hardware measurements.

| Case (simulated echo — `tools/aec/echo_sim.c`, no speaker in the loop) | ERLE |
|---|---|
| echo only, −6 dB coupling | **51.4 dB** |
| strong echo, 0 dB coupling | **50.3 dB** |
| echo + mic noise, −6 dB | 9.5 dB (see below) |

**The canceller converges on simulated echo** — ~50 dB removed, even at 0 dB (echo as loud as
the reference). This proves integration and convergence on the S3; it says nothing about a real
enclosure.

Caveats, in order of importance:

1. **A linear canceller cannot cancel clipping.** esp-sr's AEC is a **linear** adaptive filter:
   it can only subtract a filtered copy of the reference. The 2026-07-14 bench speaker
   measurement found that dense audio **sags the 5 V rail and clips** the amp output. Clipping
   is a **nonlinearity** — the echo then contains energy that is not any linear function of the
   reference, and the filter structurally cannot remove it. Until the output stage is fixed,
   real ERLE may land **far below** 50 dB regardless of the canceller. Identified first lever:
   a **≥220 µF low-ESR bulk cap on the amp VIN**. Fix the output stage before reading any real
   ERLE number as the canceller's performance.
2. **~50 dB is optimistic.** The reference is broadband noise (ideal, persistently-exciting →
   best-case convergence) and the sim echo is mostly linear (mild soft-clip). Real hardware —
   stronger speaker nonlinearity, time-varying coupling, speech reference with spectral gaps —
   will give **less** (good real-world AEC is typically ~20–40 dB). This number proves the
   wiring and convergence; it is **not** a hardware promise.
3. **The bare-AEC noise case (9.5 dB) is a metric artifact.** The bare AEC removes *echo*, not
   *noise*; with noise in the mic the total-output ERLE is noise-limited. Echo cancellation
   itself is unaffected. Attenuating the noise is the noise-suppression stage's job — see the
   full AFE below.

## Full AFE (AEC + noise suppression)

The full AFE pipeline adds WebRTC noise suppression after the AEC:
`[input] -> AEC(VOIP_HIGH_PERF, NLP_ON) -> NS(WebRTC) -> [output]`. Built via
`afe_config_init("MR", NULL, AFE_TYPE_VC, AFE_MODE_HIGH_PERF)` with `wakenet/vad/agc` off,
`aec_init` + `ns_init` on, `afe_ns_mode = AFE_NS_MODE_WEBRTC` (no neural model → no model
partition), buffers in PSRAM.

Two integration lessons (both cost a crash/hang):
- The **AFE-wrapped standalone AEC (`esp_afe_aec.h`) crashes on create** — use the bare
  `esp_aec.h`, or the full AFE.
- The full AFE processes in its **own internal task**, so **feed and fetch must run on separate
  caller tasks** — driving both from one task **deadlocks** (fetch waits for output that needs a
  feed the same blocked task can't do). Here: feed on core 0, fetch on core 1.

Results below are on **simulated echo** (`tools/aec/echo_sim.c`) and **synthesized noise** —
never validated against real acoustic echo or real helmet noise.

| Case (SIMULATED echo / SYNTHESIZED noise — no speaker in the loop) | reduction |
|---|---|
| echo only | ≥60 dB (output ≈ silence — echo gone, no near speech to keep) |
| noise only (WebRTC NS) | **9.4 dB** |
| echo + noise | 11.0 dB |

**Noise suppression works on synthesized noise — ~9–11 dB.** That is the *WebRTC* NS; the neural **NSNet**
(`AFE_NS_MODE_NET`) typically does more (~15–20 dB) but needs a model partition — a later option
if 9–11 dB is not enough at real riding-noise levels. As with the AEC numbers, these are on
synthesized noise; real helmet noise (louder, different spectrum) is the true test.

## Pending

- **NSNet** (neural NS) if WebRTC's ~10 dB is insufficient at speed — needs a model partition.
- **Real acoustic validation** — the sign-off the sim cannot give. Desk/box rig (real speaker
  nonlinearity) → helmet mounting (real coupling + noise). See `tools/aec/samples/README.md`.

---

# Real-time integration (2026-07-13)

> **Backend selection and failure behaviour (2026-07-14).** The canceller is a selectable
> backend: `-DOMI_AEC=espsr` (default) links esp-sr; `-DOMI_AEC=none` links no canceller at all
> — a declared configuration for PTT/half-duplex or physically separated transducers, not a
> fallback (see [`../mesh-node/README.md`](../mesh-node/README.md) → Echo/noise backend).
> **If esp-sr's AEC fails to initialise, `app_main` gates voice TX** instead of transmitting
> un-cancelled mic audio: passing it through would put feedback in the rider's ears, and the
> `ESP_LOGE` that used to be the only signal is invisible inside a helmet. RX still plays. The
> port reports (`omi_esp32s3_echo_noise_espsr_ok()`); the application decides.

`echo_noise_espsr.c` is now the **real bare AEC** in the voice path (was passthrough). The core
calls `process(mic, ref, 320)` per 20 ms frame; esp-sr works in 256-sample chunks, so a small
ring buffer rate-matches 320→256→320 (≈ one frame of latency, first frame primes to silence).
The **reference is the frame this node last played** to its speaker (`app_main` `memcpy(ref,
out)` after playback). The integration was brought up with no speaker attached (ref = silence →
mic passes through), which validated the plumbing only. A speaker was wired and measured
2026-07-14, but the AEC has **not** been re-measured against it: with real playout the
cancellation *should* engage with no code change — **unverified**, and the bench speaker's
clipping (above) is a known threat to it.

## The CPU story — performance config was the unlock

Inline AEC first dropped the audio loop 50→34 fps and tripped the idle WDT. `aec_us` (time in
`process()` per frame) told the story:

| Config | aec_us | txf |
|---|---|---|
| 160 MHz, `-Og` (debug), HIGH_PERF, PSRAM | ~11.7 ms | 34 |
| + internal RAM | ~11.7 ms | 34 (memory was **not** the bottleneck) |
| **240 MHz + `-O2`**, HIGH_PERF | ~8.5 ms | 47 |
| **240 MHz + `-O2`, LOW_COST, flen=2** | **~7.6 ms** | **48–50** |

The default **160 MHz + `-Og`** was throttling the whole firmware ~4–6×. Fixed in
`sdkconfig.defaults`: `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240` + `CONFIG_COMPILER_OPTIMIZATION_PERF`.
Also allocate the AEC filter state in internal RAM (`aec_create_from_config`, `caps =
MALLOC_CAP_INTERNAL`) and run the lighter `AEC_MODE_VOIP_LOW_COST` / `filter_length=2`.

Result on-target: **~48 fps voice, AEC active, no crash — against a 50 fps deadline.** 20 ms
frames mean 50 fps is the requirement, so a sustained ~48 fps is **not a pass**: the audio loop
misses its deadline on ~4% of frames with the AEC inline. Root-cause or account for it before
sign-off. The cause is **not established** — the measurement does not identify it.

`conceal=0` does **not** clear this: `conceal` counts frames the *jitter buffer* had to fill for
missing *remote* audio. It measures the receive path, not the local capture loop, and is blind to
a capture frame this node never produced.

At `aec_us ≈ 7.6 ms` core 1 is near-saturated (≈ 11 ms of the 20 ms frame at **1 talker**: AEC +
Opus + mixer), so the idle-task WDT on CPU1 is disabled
(`CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1=n`) — that core is the dedicated real-time audio core
by design.

## Frame budget on core 1 (canonical — reconciles this doc with `tdma-jitter.md`)

The AEC cost here and the decode+mix cost in `tdma-jitter.md` were measured in **separate
sessions, in separate builds, never together**. Combined on paper, against the 20 ms frame:

| Component | at 1 talker | at 7 talkers (8-node mesh) | source |
|---|---:|---:|---|
| esp-sr AEC (`aec_us`, LOW_COST/flen=2) | ~7.6 ms | ~7.6 ms (talker-independent) | this doc |
| `omi_mixer_tick` (1 encode + N decode + mix) | ~1.7 ms | ~6.3 ms mean / ~8.6 ms max | `tdma-jitter.md` |
| **Sum** | **~9.3 ms** | **~13.9 ms mean / ~16.2 ms worst case** | — |

Against 20 ms that looks survivable, but two things forbid calling it comfortable:

1. **The sum is arithmetic, not a measurement.** AEC + 7-talker mixer has **never been run
   together**. It excludes I2S capture/playout, timesync, ESP-NOW send, and scheduling overhead.
2. **At 1 talker — the ~9.3 ms row, the *easy* case — the loop already only reaches ~48 of 50
   fps.** Whatever costs that ~4% is unaccounted for and is not in the table. Extrapolating to
   ~16 ms worst case from a budget that already misses its deadline at 9.3 ms is not supported.

⇒ **The combined AEC + multi-talker load on one core is UNMEASURED.** `tdma-jitter.md`'s
decode+mix sweep ran with **no AEC**, so its "decode+mix is not a bottleneck" result is scoped to
that sweep alone and says nothing about the two running together. Measuring the combined case
needs no new hardware — just one run with both inline. Do that before any CPU sign-off.

## Honest limits / pending

- **Headroom is thin, and the 7-talker case is unmeasured.** See the budget above. The scaling
  fix is to **move the AEC to core 0** (a feed/queue pipeline off the audio core), freeing core 1
  for the mixer — the next architectural step, and what buys clean multi-talker headroom.
  Unverified without more boards.
- **The ~48/50 fps deficit is unexplained** and must be root-caused or accounted for before
  sign-off — not carried forward as a pass.
- **LOW_COST/flen=2 trades ERLE for speed** vs the bench's HIGH_PERF/flen=4 — the real cancelled
  dB on hardware (with a real speaker) is the true test.
- **NSNet** neural NS and **real acoustic sign-off** as above.
