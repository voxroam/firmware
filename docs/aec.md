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
misses its deadline on ~4% of frames with the AEC inline.

> **RESOLVED 2026-07-15 — see [The missing term](#the-missing-term--opus-encode-2026-07-15).**
> The unexplained ~4% was **Opus encode at complexity 5 (~10.2 ms/frame)**, a cost that had never
> been measured on target and was **absent from the budget table below**. It was not a rounding
> error or scheduling noise: it was the largest single term in the loop. It also had an *audible*
> consequence that went undiagnosed for two days — the "crackle".

`conceal=0` does **not** clear this: `conceal` counts frames the *jitter buffer* had to fill for
missing *remote* audio. It measures the receive path, not the local capture loop, and is blind to
a capture frame this node never produced.

At `aec_us ≈ 7.6 ms` core 1 is near-saturated (≈ 11 ms of the 20 ms frame at **1 talker**: AEC +
Opus + mixer), so the idle-task WDT on CPU1 is disabled
(`CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1=n`) — that core is the dedicated real-time audio core
by design.

## Frame budget on core 1 (canonical — reconciles this doc with `tdma-jitter.md`)

### The missing term — Opus encode (2026-07-15)

This table used to carry two rows, AEC and `omi_mixer_tick`, crediting the latter with "1 encode
+ N decode + mix". **`omi_mixer_tick` does not encode.** It decodes each talker and sums them
(`core/src/mixer.c`); the encode is a separate `omi_opus_encode` call in `app_main`'s TX path,
and it was **never timed**. The canonical budget therefore omitted its own largest term, and the
unexplained ~4% deadline miss was the visible edge of it.

Measured per phase, ESP32-S3 @240 MHz, `-O2`, 1 talker (via the `diag:` line, below):

| Phase | worst µs | note |
|---|---:|---|
| I2S capture | 105 | **not blocking ⇒ the loop is already behind** |
| esp-sr AEC | ~7,700 | as above |
| **Opus encode (complexity 5)** | **10,193** | **half the frame. Never previously measured.** |
| seal + ESP-NOW send | 1,508 | |
| RX drain (open + dedup + jitter push) | 1,985 | |
| `omi_mixer_tick` (decode + mix) | ~1,400 | |
| I2S playback | 96 | **not blocking ⇒ the DMA is running dry** |
| **Total** | **~22.5 ms** | **in a 20 ms frame ⇒ 47.6 Hz, not 50** |

**Why it was audible: a starved I2S DMA repeats.** Feeding a 50 fps I2S sink from a 47.6 fps loop
starves the TX DMA ~2.4×/s, and a starved I2S DMA **re-plays its last buffer** rather than going
silent. That repeat is a step discontinuity — a click, perceived as *"random, like rain on a
steel roof"*. It cost two days, because every clue looked exculpatory and every clue was **true**:

| Observation | Why it did not clear the firmware |
|---|---|
| `MESH_CAP` dumps of the playout buffer are clean | the repeat is made **in the DMA, downstream of every buffer firmware can capture** |
| `TONE_TEST` through the same amp + speaker is clean | that loop has no AEC, no codec, no logging — it never goes over budget |
| silence is clean | repeating silence *is* silence |
| not correlated with signal peaks | starvation is time-based, not level-based |
| both directions crackle | both nodes run the same loop |
| `ovf=0` — the mic DMA never overflows | the loss is on **playback**, not capture |

**`cap=` and `play=` are the tells.** A healthy real-time loop finishes early and *blocks* on the
hardware clock. Both returning in ~100 µs means neither ever waits — the loop is the bottleneck
and the DMAs are starving. After the fix, `cap=15,280 µs`: it waits on the mic, as it should.

**Fix and its cost.** `OPUS_SET_COMPLEXITY(5)` → **`0`**: encode ~10.2 → ~5.6 ms, loop a measured
**50.0 Hz**, crackle gone (confirmed by ear — a podcast is clearly comprehensible, pronunciation
and background audible). **Complexity 0 is a real quality trade taken to prove the mechanism**,
not a sign-off value; it leaves ~2 ms of slack, so raising it needs headroom that does not exist
today (see *Honest limits*).

**Second offender, smaller but real:** `ESP_LOG` writes the console UART **synchronously** — ~300
bytes at 115200 blocks the *calling task* ~26 ms, longer than a whole frame — and the stats were
printed **from the audio task**. Worth ~1.3 frames/s at 1 Hz. The interval is now **5 s and that
is load-bearing, not cosmetic**; the real fix is to snapshot the counters and print from core 0.

### The AEC moved to core 0 (2026-07-15) — and that is what pays for complexity 5

The scaling fix this doc had prescribed for two days is now built. `aec_task` runs the canceller
on **core 0**, fed by a depth-2 queue; the audio task hands off frame N and encodes the cleaned
frame N-1. Measured on core 1:

| | AEC inline (core 1) | AEC on core 0 |
|---|---:|---:|
| AEC cost **on the audio core** | ~7,700 µs | **20 µs** (`hand_us` — the queue handoff) |
| `cap=` (slack: loop waiting on the mic) | 17,400 µs | **22,200 µs** |
| loop rate | 50 Hz | 50 Hz |

Spending that headroom on quality: **Opus complexity 0 → 5** (`enc` ~5.6 → ~11.8 ms) and the loop
**stays at 50 Hz** with `cap=17,835 µs` of slack. Complexity 5 is **audibly better** (confirmed by
ear, A/B across two boards differing only in encoder complexity). Complexity 5 was not affordable
before this move; it is now.

Three things this costs, none of them free:

1. **+20 ms TX latency.** The pipeline is what buys the parallelism — blocking on the result
   would leave core 1 idle for exactly as long as core 0 worked, for no gain. Real regression on
   a conversational-latency product; stated, not buried.
2. **The AEC now shares core 0 with Wi-Fi**, and its cost there is noisier: `aec_us` 8.8–15.2 ms
   vs a steady ~7.6 ms inline. It is pipelined so nothing waits on it, but the ceiling is now the
   20 ms frame on *that* core — worth watching if the mesh task grows.
3. **`aecdrop`** counts frames the pipeline could not accept or return (a full queue). It primes
   to 1 at boot and must stay flat; a rising count means the canceller is not keeping up and mic
   frames are going untransmitted.

### The budget, after the fix

**Core 1** (the audio deadline), with the AEC on core 0 and Opus at complexity 5:

| Component | at 1 talker | at 7 talkers (8-node mesh) | source |
|---|---:|---:|---|
| AEC queue handoff (`hand_us`) | ~0.02 ms | ~0.02 ms | measured |
| **Opus encode (complexity 5)** | **~11.8 ms** | ~11.8 ms (talker-independent) | measured |
| seal/send + RX drain + capture/playback | ~3.6 ms | ~4+ ms (more streams to drain) | measured |
| `omi_mixer_tick` (decode + mix **only**) | ~1.4 ms | ~6.3 ms mean / ~8.6 ms max | `tdma-jitter.md` |
| **Sum on core 1** | **~17 ms — measured, 50.0 Hz** | **~24–26 ms — OVER BUDGET** | — |

**Core 0** now carries the AEC (~8.8–15.2 ms) alongside Wi-Fi and the mesh beacon.

## 8 nodes — MEASURED, and it fits (2026-07-15)

The gap this doc and `tdma-jitter.md` both flagged for two days — *"AEC + a 7-talker mixer has
never been run together"* — is now closed. `-DSYNTH_LOAD=1` on the peer, k ramped to 7, AEC live
on core 0, Opus at complexity 0, measured on the receiving board:

```
talk=7  rxok=350  dec=350  con=0  mix=6602/9907us | loops=50  enc=6644  cap=109
```

| | |
|---|---|
| `dec=350` | 7 talkers × 50 fps — every stream decoded, nothing dropped |
| `loops=50` | **the 20 ms deadline is met at the full 8-node design load** |
| `con=0–3`/s | <1% of 350, and that is *radio* loss being concealed, not CPU misses |
| `mix=6.5 ms mean / 9.5 ms max` | the first AEC + 7-talker measurement; close to the 6.3/8.6 ms of the no-AEC sweep |
| `cap=109 µs` | ~0.1 ms of slack — thin, but **pessimistic**: see below |

**The measurement is conservative.** The receiving board also ran the synth build, so it was
serialising *seven* encode-and-send passes instead of the one a real node sends — a documented
artifact of the sweep (`tdma-jitter.md`). Real per-node TX is lighter, so the true margin exceeds
the ~0.1 ms observed. A pass carrying the artifact is a pass without it.

**Both design decisions are therefore measured, not argued:**

| Decision | Verdict |
|---|---|
| **AEC on core 0** | **Required.** Inline adds ~7.7 ms to a ~19.9 ms loop ⇒ ~27 ms. Hard fail at 8 nodes, at any complexity. |
| **Opus complexity 0** | **Required for 8 nodes.** Complexity 5 costs ~5.1 ms more ⇒ ~25 ms ⇒ fail. Complexity 5 is *audibly* better (blind A/B, below) and fits at 1 talker, making it a deliberate **2–4 node** setting — not a free upgrade. |

⇒ The 2–8 node scope is a locked project constraint and audio quality is not, so **complexity
0 + AEC on core 0 is the shipping configuration**, and the pipeline's +20 ms of TX latency is the
price of that scope rather than a luxury.

### The complexity trade is real — measured by ear (2026-07-16)

**Blind A/B, controlled source.** A podcast was played from a laptop into each talker's mic in
turn — identical content through both encoders, which speaking cannot achieve — and the listener
judged at the far node *before* knowing which unit was which. Verdict: **complexity 5 is audibly
better**; complexity 0 is *"rather sharp to the ear"*, consistent with a cruder rate-distortion
search at 16 kbps.

Two procedural notes, because an earlier attempt at this test was **invalid**:

- **Only the TALKER's complexity matters.** Opus decode is complexity-independent, so a board's
  own setting has no effect on what leaves its speaker. Judge the encoder you spoke into.
- **Identify boards by machine, not memory.** The two kits are physically identical and *both
  images report the same `fw=`* — the commit is the same, only the flag differs. `elf_sha`
  distinguishes them without booting (`tools/board-id.sh`), and the node prints
  `opus: complexity=N` in its boot banner. The 2026-07-15 A/B was discarded precisely because the
  units got mixed up.

**The trade may be escapable.** Moving the mixer/decode to core 0 — as the AEC already is — would
free ~8.6 ms on core 1 ⇒ ~17 ms at 7 talkers, i.e. complexity 5 *and* 8 nodes. Core 0 would then
carry AEC ~9 ms + mix ~8.6 ms + Wi-Fi, which is tight. **Measure it (`-DSYNTH_LOAD=1`, k=7); do
not reason about it.** Until that measurement exists, complexity 0 stands as the default.

**What is still unmeasured:** 8 *real* boards. This sweep proves the receiver's CPU carries seven
decoded streams; it does not prove channel behaviour, relay, or self-heal at that size — those
need real nodes (`tdma-jitter.md` → 4 boards unblocks routing).

### Measuring this yourself — the `diag:` line

Added 2026-07-15, because none of the above was visible before. A **mean** of 47 good frames
hides one bad frame; the **max** is what found this.

```
diag: loops=250 loop_max=41946us | txfail=0 ovf=0 | WORST-US cap=15280 enc=5649 tx=1518 rx=1949 play=2037
```

| Field | Healthy | Meaning when unhealthy |
|---|---|---|
| `loops` | 50/s (250 per 5 s window) | below 50 ⇒ the loop is over budget; a DMA is starving |
| `loop_max` | ~20 ms | a tail ⇒ something blocks the audio task (UART logging is a known one) |
| `txfail` | 0 | `esp_now_send` rejecting frames — seq still advances, so the receiver conceals |
| `ovf` | 0 | I2S **RX** DMA overflow: captured mic audio discarded. Silent — no seq gap, so nothing downstream can see it |
| `cap` | **blocks (~15 ms)** | ~100 µs ⇒ the loop is behind; a DMA backlog feeds it instantly |
| `play` | blocks (~2 ms) | ~100 µs ⇒ TX DMA is empty and repeating buffers ⇒ **clicks** |
| `enc` | ~5.6 ms @ complexity 0 | the knob to tune against the budget |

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
