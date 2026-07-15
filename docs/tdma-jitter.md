# Soft-TDMA jitter on ESP-NOW — bench measurement

Two ESP32-S3-WROOM-1U nodes, full-duplex Opus voice over ESP-NOW broadcast (STA mode,
channel 1, `WIFI_PS_NONE`), 20 ms frames. One node runs the shared clock; the other
disciplines to it via the beacon EMA (`omi/timesync`). Frame arrival timestamped in the
Wi-Fi RX callback (`recv_cb`, `esp_timer_get_time()`), inter-arrival deviation from the
20 ms period reported once/second as `iat maxdev`.

## What was tested

The locked design assumes time-synchronized TDMA slots buy two things: (a) precise arrival
timing and (b) collision avoidance. This measures whether app-level slot-gating of
`esp_now_send()` can deliver (a) — i.e. whether the frame-arrival jitter is driven by
CSMA contention between nodes (which slotting removes) or by something below our code.

Isolation experiment: gate voice TX on master status so exactly one node transmits into an
otherwise idle channel (the slave goes RX-only). Compare its arrival jitter to the
both-transmitting case.

## Numbers

| Config | Transmitters | contention | `iat maxdev` | Loss (`conceal`) |
|---|---|---|---|---|
| Both TX (steady state) | 2 | yes | ~5.5–9.9 ms | 0 |
| Master only, slave RX-only | 1 | none | ~10–11 ms | 0 |

Timesync in both configs: offset stable to ~±100–200 µs, drift ~130 µs over 15 s. (Absolute
offset magnitude just reflects the boot-time gap between boards; only stability matters.)

Full frame rate in both configs (`rx=51/s`), zero concealment — no frames lost, they arrive
spread ±10 ms around the 20 ms period.

## Conclusion

**Removing contention did not reduce jitter** (single transmitter is if anything marginally
worse, within run-to-run noise). The ±10 ms arrival jitter is **intrinsic to the ESP-NOW /
Wi-Fi-stack path** — the interval between `esp_now_send()` and actual over-the-air TX (MAC
DIFS + backoff, scheduled by the Wi-Fi task on the other core) plus RX-callback delivery
latency — all **below** where firmware runs.

Implications, in order of importance:

1. **App-level soft-TDMA cannot tighten arrival timing on ESP-NOW.** The jitter floor
   (~10 ms) sits under `esp_now_send()`; no amount of scheduling *when we call it* moves it.
   Precise slotting is off the table on this radio.
2. **The jitter buffer is mandatory and sufficient at this scale.** 60 ms depth absorbs the
   ±10 ms cleanly (`conceal=0`) in every config. This is the real jitter defense, not slots.
3. **Timesync works and is worth keeping** — locks to sub-ms and stays there. It remains the
   foundation for *coarse* channel-time allocation (see below), just not for tight timing.
4. **At 2 nodes, contention is a non-problem.** No loss with or without it. TDMA's actual
   job — preventing channel saturation / RX-queue overflow when many nodes talk at once —
   is **not exercised by 2 boards** and cannot be measured here.

## Roadmap correction

The premise behind "time-synchronized TDMA slots for the core group" was slotting → timing
precision + collision avoidance. The bench falsifies the first (stack floor ~10 ms) and
cannot yet test the second (needs many simultaneous talkers). What is proven to carry the
2-node link: **timesync + jitter buffer, no TDMA**. Slot-gated TX was therefore *not* built —
it would code to a hypothesis this measurement rejects.

TDMA is not dead; it is **re-scoped** from "precise slots" to "coarse channel-time
allocation to prevent saturation at 6–8 talkers," and **deferred until that regime is
testable**.

## What re-assessment needs

Two distinct things are gated on board count — they are not the same test:

- **The TDMA / saturation question** (does uncoordinated broadcast overflow the channel or
  the RX queue, and does coarse slotting prevent it?). This bites only near the design
  ceiling. Back-of-envelope: `RX_QUEUE_DEPTH = 8`, the audio task drains the queue once per
  20 ms; with `N` nodes a receiver sees `(N-1) × 50` fps ⇒ `(N-1)` frames per drain window.
  - 2 nodes → 1 frame/window (measured: no loss).
  - 4 nodes → 3 frames/window — still well under depth 8; **likely still `conceal=0`**, so
    4 boards probably shows *nothing* on this axis.
  - 6 nodes → 5/window; **8 nodes → 7/window ≈ the depth-8 limit** — this is where loss
    onset and the TDMA payoff should appear.
  ⇒ A real answer needs **6–8 physical boards**, not 4.
  - Cheaper alternative that needs no new boards: **synthetic multi-stream load** — have each
    of the 2 boards emit `k` frames per 20 ms tagged with distinct source UIDs, raising
    aggregate channel load and RX rate to mimic `2k` nodes. Tests the airtime / RX-queue
    cliff (the actual TDMA question) directly; does **not** test spatial topology or relay.

- **The mesh routing question** (relay hop-limit, self-heal on node drop). Needs a topology
  where not every node hears every other, forcing a relay path, plus a spare for the path to
  re-route through when one drops. Minimum **4 boards**, physically placed (or RF-attenuated)
  so the graph is not fully connected. 4 boards unblocks *this*, but — per the arithmetic
  above — will not yet trigger channel saturation.

**Summary:** 4 boards is the minimum to start the *routing / self-heal* work, and the first
point where >2 simultaneous talkers exist at all — but the *TDMA-necessity* measurement needs
**6–8 boards** (or synthetic multi-stream load on the 2 in hand) to reach the saturation
regime where slots would earn their place.

---

# Synthetic multi-stream load sweep (2026-07-13)

Rather than wait for 6–8 boards, each of the 2 boards fakes `k` talkers: encode the mic once,
then seal + frame + broadcast `k` copies with distinct originator UIDs (disjoint ranges per
board, `0x00+` master / `0x40+` slave — nonce is `originator‖seq`, so each is a valid,
non-nonce-reusing, correctly-deduped frame). `k` ramps 1→10, one step / 8 s, in lockstep off
the shared disciplined clock (`omi_timesync_now`), so aggregate channel load `= kA + kB` is
well-defined. Built with `idf.py -DSYNTH_LOAD=1 build` (dormant otherwise — never in the
product firmware). `SYNTH_LOAD` is the CMake cache variable; `OMI_SYNTH_LOAD` is the compile
definition it sets (`mesh-node/main/CMakeLists.txt:20-26`) — setting the latter on the command
line does nothing and silently builds **product** firmware. New metrics: `txf` (frames sent/s), `rxok` (opened+deduped/s), `rxdrop`
(RX-queue overflow/s, counted in `radio_espnow.c`).

## Result — no saturation cliff

| k/board | aggregate ch. fps | delivered (rxok / other's txf) | rxdrop/s | loss |
|--------:|------------------:|-------------------------------:|---------:|-----:|
| 1 | 100 | 50 / 50   | 0     | 0% |
| 4 | ~327 | 162 / 163 | 0     | <1% |
| 5 | ~370 | 186 / 187 | ~0    | <1% |
| 8 | ~469 | 233 / 234 | 0–2   | ~1% |
| 10 | ~530 | 262 / 266 | 0.6–4 | ~1.5% |

- **The depth-8 RX queue does not catastrophically overflow.** `rxdrop` stays ≤ ~1.5% even at
  ~530 aggregate fps / ~266 fps into one receiver. The single-task drain keeps up.
- **Frame delivery holds 98–99.5%** across the whole sweep. Loss rises gently and monotonically
  with load — no cliff — and stays inside PLC/FEC tolerance for voice.
- **At the 8-node-equivalent channel load (`k≈4–5`, ~400 fps aggregate), drops are ~0.** The
  regime TDMA was meant to rescue does not collapse on ESP-NOW at this scale.

## Caveats — what the sweep does and does not prove

- **Per-stream framerate collapses under the fake load** (50 fps at k=1 → 26 fps at k=10),
  because one audio task serially encodes/seals/sends all `k` streams. This is a **test
  artifact** — a real node only ever sends its own 1 stream — but it exposes a real ceiling:
  **~260–280 successful `esp_now_send`/s from the single audio task**. Irrelevant to normal
  1-stream TX; relevant if a node ever **relays/forwards** others' frames. Because of the
  collapse, a single receiver was driven to ~266 fps, not the full 350 fps a 7-talker node
  would see — so the RX-queue result covers ~6 full-rate talkers, extrapolating (not measured)
  to ~2–3% at 7.
- **Decode + mix load is NOT tested.** The firmware still decodes one stream through a single
  jitter buffer; the `k` synthetic streams stress the *channel* and *RX queue*, not the
  receiver's Opus-decode/mix path. A real 8-node node does **1 encode + 7 decode + mix** per
  20 ms — untested until per-originator multi-talker mixing exists. This is the next real
  scaling unknown, and needs the mixer (+ ideally 4+ boards), not more synthetic load.

## Bearing on TDMA

Compounds the Part-1 finding. Part 1: slots **can't tighten timing** (stack floor ~10 ms).
This: slots **aren't needed to prevent channel / RX-queue collapse** either — loss stays
~1–2% up to ~20-talker-equivalent channel load. TDMA's justification shrinks to essentially
nothing at this scale. The genuine scaling risks that remain are **receiver decode+mix CPU**
(measured next, below) and **TX throughput under relay** (~260–280 send/s ceiling) — **neither
addressed by TDMA slots.** Recommendation stands: do not build slot-gated TX.

---

# Decode + mix CPU sweep (2026-07-13)

The one scaling unknown the load sweep left open: can a node **decode + mix** every remote
talker inside the 20 ms frame budget? Built the multi-talker mixer (`core/src/mixer.c`: one
jitter buffer + one Opus decoder per originator, summed + soft-limited per playout tick,
`OMI_MIXER_MAX_TALKERS = 8`) and wired it into `mesh-node` in place of the single
buffer/decoder. With `-DSYNTH_LOAD=1` each board fakes `k` talkers (k ramps 1→7, the
receiver then decodes `k` distinct streams), and the audio task times each `omi_mixer_tick`
(1 encode + N decode + mix — the real per-node cost at N+1 nodes) against the 20 ms budget.

## Result — decode+mix is not a bottleneck

| talkers | tick mean | tick max | % of 20 ms |
|--------:|----------:|---------:|-----------:|
| 1 | 1.7 ms | 2.0 ms | 9% |
| 2 | 2.4 ms | 3.0 ms | 12% |
| 4 | 3.9 ms | 4.5 ms | 19% |
| 6 | 5.4 ms | 9.8 ms | 27% |
| **7 (8-node mesh)** | **6.3 ms** | 8.6 ms | **~31%** |

Each additional talker costs ~0.75 ms (one Opus 16 kHz decode + a 320-sample add). At the full
8-node target — a node hearing 7 others — the tick takes **~6.3 ms mean / ~8.6 ms worst-case,
~31 % of the frame budget**. Note the tick is defined above as **1 encode + N decode + mix**, so
**the encode is already inside these numbers** — it must not be added again. (The k=1 row,
~1.7 ms, is encode + *one* decode + mix, not the encode alone; the encode's isolated cost was
never measured.) What the 20 ms must still cover beyond the tick: I2S capture/playout, the AEC,
timesync and ESP-NOW send. Mixer boots fine with 8 decoders (the 8 MB PSRAM absorbs their heap;
internal RAM is untouched). Delivery held ~99 %, RX-queue drops ≤ 1/s across the sweep.

**Conclusion: decode+mix alone is not the bottleneck — but this sweep ran with NO AEC.** That is
the load-bearing caveat. `aec.md` measures the esp-sr AEC at **~7.6 ms** on this same core and
reaches the opposite verdict ("headroom is thin").

> **Updated 2026-07-15 — the paper sum here was missing a term.** Both this doc and `aec.md`
> omitted **Opus encode**, which is *not* inside `omi_mixer_tick` (that only decodes and mixes)
> and had never been timed: **~10.2 ms/frame at complexity 5**. That, not scheduling noise, was
> the "~48 of 50 fps"; it starved the I2S TX DMA into repeating buffers, which was the audible
> crackle. At complexity 0 (~5.6 ms) the loop is a measured **50.0 Hz** at 1 talker.
> **The 7-talker case now sums to ~23–25 ms — over the 20 ms frame.** See `aec.md` → *The missing
> term*, which is canonical.

> **MEASURED 2026-07-15 — it fits, once the AEC is off the audio core.** The combined case is no
> longer arithmetic: with `-DSYNTH_LOAD=1` ramped to k=7, the esp-sr AEC live on **core 0**, and
> Opus at complexity 0, the receiver holds `loops=50` with `dec=350` (7 talkers × 50 fps) and
> `con<1%`. Mixer cost with the AEC running: **6.5 ms mean / 9.5 ms max** — close to this doc's
> no-AEC sweep (6.3/8.6 ms), so that result generalises better than it had any right to.
> The two enabling decisions are both *required*: AEC inline would add ~7.7 ms (⇒ ~27 ms, fail),
> and Opus complexity 5 would add ~5.1 ms (⇒ ~25 ms, fail — it is a 2–4 node setting).
> Canonical write-up: `aec.md` → *8 nodes — MEASURED*.

⇒ The combined load **was** unmeasured and the corrected paper sum predicted failure; the real
measurement says it fits with the AEC moved. The reconciled budget lives in `aec.md` → *Frame
budget on core 1* — treat that as canonical.

Status of what remains:
- **esp-sr AEC is integrated and live** (50.0 fps since 2026-07-15, `aec.md`) — **not**
  speaker-gated as code. What is speaker-gated is its **real acoustic validation**; every ERLE
  number to date is against a software echo simulator.
- **Relay / self-heal topology** — unimplemented; needs 4+ boards.
- **AEC + multi-talker CPU together** — needs no new hardware, just a combined run. Untested.
