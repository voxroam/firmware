# AEC echo-simulation samples

Fully synthetic reference material for developing acoustic echo cancellation (AEC) **before a
physical speaker exists** — see `../echo_sim.h` and `../../../docs/aec.md`. Every file here is
generated (TTS voices + the deterministic `echo_sim` + a synthesized noise bed); **no personal
recordings**. Regenerate with `sh regen.sh` (needs macOS `say`, cmake/ninja, python3).

## The scenario

One node's microphone in a helmet. A **remote** rider's voice plays on **your** speaker and
leaks acoustically into **your** mic, on top of **your** own voice. AEC must remove the leaked
remote voice (it knows the reference — the signal sent to the speaker) while preserving yours.

- **near-end** = your local voice — must be *preserved* (TTS male, `near_local_male.wav`)
- **far-end / reference** = remote voice played to your speaker — its echo must be *cancelled*
  (TTS female, `far_remote_female.wav`)

## Files

| File | What it is | Rate |
|---|---|---|
| `far_remote_female.wav` | Clean remote voice = the AEC **reference** (what drives the speaker) | 8 kHz |
| `near_local_male.wav` | Clean local voice = the near-end to preserve | 8 kHz |
| `echo_only.wav` | The reference after the simulated speaker→mic path — **the echo in isolation** | 16 kHz |
| `noise_bed.wav` | Synthesized motorcycle-at-speed noise (wind gusts + ~115 Hz engine rumble) | 16 kHz |
| `mic_sim.wav` | Simulated mic = near + echo (no noise) — the clean AEC input | 16 kHz |
| `mic_sim_noisy.wav` | Simulated mic = near + echo + noise bed — the realistic AEC+NS input | 16 kHz |

Sources are 8 kHz (the bench rate); the demo upsamples to the 16 kHz AEC rate for the renders.

## Echo path parameters (in `regen.sh` / `echo_sim`)

- **Delay** 8 ms (128 @16k) — short, because this is the *local* speaker→mic leak (buffering),
  not the network round-trip. It blends rather than slapping back; that is correct.
- **Tail** 16 ms (256 taps) — a small hard cavity, not a reverberant room.
- **Coupling** −6 dB relative to the reference (a passive path attenuates).
- **Coloring** cheap-transducer band: HPF ~450 Hz → +6 dB peak ~2 kHz → LPF ~3.6 kHz (tinny/boxy,
  not hi-fi). Linear, so AEC still cancels it.
- **Noise** (noisy file only) +6 dB voice-over-noise SNR, added to the **mic only** — not the
  reference — so AEC cannot cancel it; only the noise-suppression stage can attenuate it.

## Using a real noise recording instead of the synth bed

The synth bed is a guess. To substitute a real recording (e.g. GoPro riding audio), set
`OMI_NOISE_WAV` to a **16 kHz mono** WAV when running the demo:

    ffmpeg -i ride.mp4 -ac 1 -ar 16000 -ss 300 -t 40 noise16.wav
    OMI_NOISE_WAV=noise16.wav ../../../host/build/aec_echo_demo near.wav far.wav out.wav -6 6

Caveat: a GoPro mic is wind-*exposed* (bike/chin mount), while the helmet intercom mic is
sheltered near the mouth — so GoPro noise likely *overstates* wind versus what the intercom mic
gets. Real, but a harsher/different mic position. Such recordings are kept **local, not
committed** (personal footage, and the repo is public).

## Honest limits

The simulation reproduces a **linear echo path + a memoryless nonlinearity + a plausible noise
bed**. It does **not** reproduce the real enclosure's true impulse response, its resonances,
structural (vibration) coupling, the real speaker's distortion, or *your* helmet's actual noise
at speed. A good result on these samples means the AEC is **wired correctly and cancels a
plausible echo** — it is **not** sign-off for the helmet. Final validation needs the real
acoustic loop (speaker + mic in a representative shell). The gold-standard noise source is a
real helmet-at-speed recording, not this synthesized bed.
