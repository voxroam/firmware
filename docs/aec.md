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
2. **The noise case (9.5 dB) is a metric artifact, not AEC failure.** The bare AEC removes
   *echo*, not *noise*; with noise in the mic the output still contains the noise, so the
   total-output ERLE is noise-limited. Echo cancellation itself is unaffected. Attenuating the
   riding noise needs the **noise-suppression** stage (the full AFE), which is a separate
   integration (and hit the crash above) — pending.

## Pending

- **Noise suppression** via the full AFE (`afe_config` with `se_init`) — resolve the AFE-task
  crash, or run the AFE in its intended feed/fetch task model.
- **Product port**: implement `echo_noise_espsr.c` for real (currently passthrough) with the
  256-sample chunk buffered against the 320-sample (20 ms) voice frame; mind the added latency.
- **Real acoustic validation** — the sign-off the sim cannot give. Desk/box rig (real speaker
  nonlinearity) → helmet mounting (real coupling + noise). See `tools/aec/samples/README.md`.
