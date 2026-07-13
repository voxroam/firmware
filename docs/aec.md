# Acoustic echo cancellation (AEC)

Speaker and mic share one helmet shell, so the far-end audio played to the speaker leaks into
the mic. Left in, that leak is transmitted back and the remote rider hears themselves echo.
Each node cancels the leak from its own mic using the reference (the signal it sent to its
speaker). AEC is mandatory for open-mic full duplex (see the top-level spec).

## Pre-hardware development

The speaker is not yet wired, so the echo is simulated in software to develop and measure the
canceller first (`firmware/tools/aec/echo_sim.c`): bulk delay + a decaying enclosure impulse
response + cheap-transducer band-coloring + a soft-clip nonlinearity. Reference material and an
audible demo are in `firmware/tools/aec/samples/`. **Honest limit:** the sim reproduces a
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

## Result (2026-07-13)

| Case | ERLE |
|---|---|
| echo only, −6 dB coupling | **51.4 dB** |
| strong echo, 0 dB coupling | **50.3 dB** |
| echo + mic noise, −6 dB | 9.5 dB (see below) |

**The canceller works** — ~50 dB of echo removed, even at 0 dB (echo as loud as the reference).
Integration proven on the S3.

Caveats, in order of importance:

1. **~50 dB is optimistic.** The reference is broadband noise (ideal, persistently-exciting →
   best-case convergence) and the sim echo is mostly linear (mild soft-clip). Real hardware —
   stronger speaker nonlinearity, time-varying coupling, speech reference with spectral gaps —
   will give **less** (good real-world AEC is typically ~20–40 dB). This number proves the
   wiring and convergence; it is **not** a hardware promise.
2. **The bare-AEC noise case (9.5 dB) is a metric artifact.** The bare AEC removes *echo*, not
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

| Case | reduction |
|---|---|
| echo only | ≥60 dB (output ≈ silence — echo gone, no near speech to keep) |
| noise only (WebRTC NS) | **9.4 dB** |
| echo + noise | 11.0 dB |

**Noise suppression works — ~9–11 dB.** That is the *WebRTC* NS; the neural **NSNet**
(`AFE_NS_MODE_NET`) typically does more (~15–20 dB) but needs a model partition — a later option
if 9–11 dB is not enough at real riding-noise levels. As with the AEC numbers, these are on
synthesized noise; real helmet noise (louder, different spectrum) is the true test.

## Pending

- **NSNet** (neural NS) if WebRTC's ~10 dB is insufficient at speed — needs a model partition.
- **Real acoustic validation** — the sign-off the sim cannot give. Desk/box rig (real speaker
  nonlinearity) → helmet mounting (real coupling + noise). See `tools/aec/samples/README.md`.

---

# Real-time integration (2026-07-13)

`echo_noise_espsr.c` is now the **real bare AEC** in the voice path (was passthrough). The core
calls `process(mic, ref, 320)` per 20 ms frame; esp-sr works in 256-sample chunks, so a small
ring buffer rate-matches 320→256→320 (≈ one frame of latency, first frame primes to silence).
The **reference is the frame this node last played** to its speaker (`app_main` `memcpy(ref,
out)` after playback). With no speaker yet, ref is silence → mic passes through, validating the
plumbing; when the amp/speaker land, cancellation is live with no code change.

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

Result on-target: **~48 fps voice, `conceal=0`, AEC active, no crash.** At `aec_us ≈ 7.6 ms`
core 1 is near-saturated (≈ 11 ms of the 20 ms frame: AEC + Opus + mixer), so the idle-task WDT
on CPU1 is disabled (`CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1=n`) — that core is the dedicated
real-time audio core by design.

## Honest limits / pending

- **Headroom is thin.** ~7.6 ms of the budget is the AEC at **1 talker**. At 7 talkers the mixer
  adds ~8 ms → the frame gets tight. The scaling fix is to **move the AEC to core 0** (a
  feed/queue pipeline off the audio core), freeing core 1 for the mixer — the next architectural
  step, and what buys clean multi-talker headroom. Unverified without more boards.
- **LOW_COST/flen=2 trades ERLE for speed** vs the bench's HIGH_PERF/flen=4 — the real cancelled
  dB on hardware (with a real speaker) is the true test.
- **NSNet** neural NS and **real acoustic sign-off** as above.
