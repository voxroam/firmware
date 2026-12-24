# Voxroam

An open-source motorcycle helmet intercom: a small self-healing voice mesh (2–8 riders)
with a separate consumer link for phone, music, and navigation audio.

The commercial mesh intercoms (Cardo, Sena) are closed and mutually incompatible. This
project is the open equivalent — the goal is the same relationship ExpressLRS has to TBS
Crossfire in the RC world: an open, documented, hackable protocol and firmware that any
builder or vendor can implement, competing on openness and interoperability rather than
price.

## Why this exists

Success is **affordable, interoperable, real mesh in every helmet — even if this project never
sells a single unit.** If a manufacturer (Maxto, or anyone) ships a genuine self-healing mesh
built on this, **the rider wins — and that is the goal, not a threat.** We compete with the
closed, incompatible silos that keep riders locked to one brand, not with each other. The day
a rider on one brand can talk to a rider on another is the day those walled gardens stop
mattering.

That reframes every design choice: the licenses are **copyleft** so improvements stay open and
no one can re-close it; the name is held as the project's **mark** to protect a quality signal, not a market;
the numbers are kept **honest** because the job is to inform riders, not sell them; and the
whole thing optimizes for **adoptability** — easy to build, flash, and interoperate — because
the more people who ship it, the bigger the win.

**Credit — this project is inspired by [ExpressLRS](https://www.expresslrs.org/).** ELRS proved
that an open, community-built protocol on cheap hardware can outrun the closed incumbents and
put good technology in everyone's hands. It reshaped long-range RC control by being open and
excellent rather than proprietary. We're aiming that same idea at motorcycle intercoms. Thank
you to the ELRS community for lighting the path.

## Status

**Working two-node prototype, not a finished intercom. Looking for contributors.** Active
development paused in 2026-07: the author currently has little time for it, and the
repositories are published so others can carry the work forward — see
[Picking this up](#picking-this-up).

Platform: **ESP32-S3**. Two bench units carry full-duplex, AES-CCM-sealed Opus voice over
ESP-NOW at a sustained 50 fps, with a multi-talker mixer, a phone (A2DP) bridge, and a
measured 8-node CPU budget. **Not working: the echo canceller does not cancel real acoustic
echo**, so open-mic full-duplex in a shared speaker/mic shell howls. TDMA slots, timesync and
self-heal pass in host simulation only; they are not wired into the on-device mesh task.
Nothing has been tested on more than two boards, in a helmet, or on the road.

The itemised list — validated / works but rough / broken — is in
[`mesh-node/README.md`](mesh-node/README.md#status). That list is the authority; where any
other document in this repo reads more optimistically, it is stale.

## Picking this up

Contributions are welcome, and so are forks; the licences are meant for that. Replies to
issues and pull requests may be slow. Anyone who wants to co-maintain the project, or take
it over, can say so in an issue.

Open work, most blocking first:

1. **AEC on real echo.** Suspected cause is reference/echo time misalignment (~90 ms I2S
   playback DMA against esp-sr `filter_length=2`). Measure the round-trip delay, then delay
   the reference or cut the DMA depth. Single node, no second board needed. Note esp-sr's
   canceller is linear: clipping from supply sag cannot be cancelled at all.
2. **Wire timesync / TDMA slots / self-heal into the device.** Implemented and passing in
   `host/mesh_sim.c`; the on-device mesh task only broadcasts presence beacons.
3. **Test on 4–8 real boards.** CPU load at 8 nodes is measured with synthetic talkers;
   channel behaviour, relay and self-heal at that size are untested.
4. **Opus complexity versus node count.** Complexity 5 sounds better in a blind A/B but only
   fits 2–4 nodes; the default is 0. Moving the mixer to core 0 may fit both — unmeasured.
5. **Phone-audio ducking** release timing pumps between phrases; constants are first-fit.
6. **Speaker output level** is capped low because the 5 V rail sags under the amplifier.
   Meter the rail at the amp under dense audio before choosing between a bulk capacitor and
   a stiffer supply (arithmetic in the hardware repo, `schematics/devkitc-digital/bom.md`).
7. **Hardware:** only the `devkitc-digital` bench build exists. No PCB, no battery
   measurement, no enclosure beyond a placeholder, no wind or SPL test.

The esp-sr licence conflict and its GPLv3 §7 exception are explained in
`LICENSE-EXCEPTION.txt`; building with `-DOMI_AEC=none` links no esp-sr. The name "Voxroam"
is an unregistered mark.

---

## Scope

**In scope**
- 2–8 node self-healing voice mesh, full-duplex, low latency (target < 50 ms one-way).
- Independent consumer link: Bluetooth A2DP/HFP sink for phone call / music / GPS nav,
  mixed into the local audio with priority ducking.
- Acoustic echo cancellation, noise suppression, and automatic gain control in the helmet.
- Private group formation from a shared passphrase.

**Out of scope (non-goals)**
- Large groups (> 8) or long-haul multi-hop range comparable to Cardo/Sena marketing
  numbers. See [range-vs-bitrate](#hard-constraints).
- Competing on retail price against mass-manufactured units.
- Cross-compatibility with Cardo DMC or Sena Mesh (both closed proprietary protocols).
- **Sharing phone-sourced audio (music or navigation) across riders.** Each rider's phone
  audio stays local to their own node; only intercom *voice* is shared. Navigation is
  position-specific — one rider's "turn left in 200 m" is wrong, not just unwanted, for a
  rider 100 m back or on a different route. Scoping music to a specific rider (e.g. a
  passenger) would require rider↔passenger pairing, reintroducing the per-bike pairing and
  role hierarchy the flat binding-phrase mesh exists to avoid. The only Bluetooth link is a
  private phone→own-node A2DP sink. (This also removes any motive to chase LC3 / LE Audio —
  its perceptible benefit in a helmet at speed is negligible.)

---

## Design decisions

| Decision | Status | Choice |
|---|---|---|
| Rider scale | **Locked** | 2–8 nodes, self-healing |
| Group-comms MAC | **Locked** | **Full self-healing TDMA + hop-limited relay mesh — the primary goal**, *not* pure flooding |
| Build sequencing | **Locked** | Incremental bring-up toward the mesh. Contention is **not** shipped as a product — a minimal broadcast link is retained only as bring-up scaffolding (step 0). No fixed deadline; optimize for reaching the hard target + sustaining momentum. See [Build sequencing](#build-sequencing-incremental-bring-up-toward-the-mesh) |
| Group formation | **Locked (approach)** | Binding phrase → hashed group UID → slot map + hop schedule + AES key |
| Audio: AEC/AGC/NS | **Locked** | Mandatory. Not optional for a shared speaker+mic enclosure |
| Voice codec | **Locked (approach)** | Opus ~16 kbps, 20 ms frames. G.722/Codec2 as lighter-CPU alternatives. LC3 dropped — no open ESP32 port |
| Firmware base | **Locked (approach)** | Adopt existing audio/radio primitives (see [Prior art & reuse](#prior-art--reuse)); build only the coordination layer |
| Platform-agnostic core | **Locked** | Portable core + bounded per-platform port (see [Porting layer](#porting-layer)) |
| Licensing | **Locked** | GPLv3 firmware · CERN-OHL-S hardware · CC-BY-SA docs |
| **RF platform / SoC** | **Open** | Trade study below; ESP32-S3 recommended default. Port design keeps this swappable |
| Consumer-link radio | **Open** | Follows platform choice (separate BT SoC, or second radio) |
| AEC implementation | **Open** | Software (esp-sr) for prototype → dedicated hardware codec as the platform-agnostic endgame |

---

## System architecture

### Two functional domains

Every credible mesh intercom separates **group-comms transport** from the **consumer
Bluetooth link**. Cardo DMC and Sena Mesh run a dedicated 2.4 GHz mesh radio that is
independent of the Bluetooth chip handling phone/music/nav; Sena adds a second Bluetooth
processor specifically so mesh voice and streamed audio run concurrently.

Note the distinction from budget units: the Maxto M6s and similar "dual-chip" units use
**two Bluetooth SoCs split by audio role** (link vs. media) — confirmed for the M6s (dual
Qualcomm BT 5.0). Their "mesh" runs **over Bluetooth**, with no dedicated mesh radio. That
architecture — BT group vs. a dedicated mesh radio — is the real, verifiable distinction from
this project, which follows the premium pattern (a dedicated group-comms radio separate from
the consumer link). We deliberately do **not** claim a specific "collapses past N riders"
figure for them: that failure mode is plausible for Bluetooth groups but we found no credible
independent test to cite, and inflating a competitor's weakness would violate the same
honesty rule we apply to our own numbers.

```
  ┌─────────────────────────┐        ┌──────────────────────────┐
  │  Consumer-Link SoC       │        │  Mesh + Audio SoC         │
  │  (Bluetooth A2DP/HFP)    │        │  (group-comms radio +     │
  │                          │ prio.  │   voice DSP + mixer)      │
  │  phone / music / nav ────┼──GPIO──┼─▶ duck intercom on nav/   │
  │                          │ (LOW)  │   call event              │
  └─────────────────────────┘        │                           │
                                      │   I2S mic ──▶ AEC/AGC/NS  │
                                      │              ──▶ encoder  │
                                      │              ──▶ radio TX │
                                      │   radio RX ──▶ decoder    │
                                      │              ──▶ mixer    │
                                      │              ──▶ I2S amp  │
                                      └──────────────────────────┘
```

The GPIO priority line (active-LOW) is a hardware flag from the consumer SoC to the mesh
SoC: "nav prompt / phone call active, duck the intercom now." It bypasses the audio path,
so ducking is deterministic and low-latency.

### Audio path

Speaker and mic sit centimeters apart in a hard reverberant helmet shell. Without echo
cancellation the far end hears itself, and full-duplex operation feeds back. This is not
optional — every commercial unit runs a DSP echo/noise chain (Cardo "Natural Voice",
Sena "Advanced Noise Control").

```
  mic ─▶ [AEC] ─▶ [noise suppression] ─▶ [AGC] ─▶ [VAD gate] ─▶ encoder ─▶ radio
              ▲
              └── reference: decoded far-end + local playback (available digitally on I2S)
  radio ─▶ decoder ─▶ [jitter buffer] ─▶ [packet-loss concealment] ─▶ mixer ─▶ amp
```

The AEC reference signal is whatever is played to the speaker (far-end voice + ducked
music/nav), available digitally at the I2S output — so software AEC is feasible on an SoC
with DSP headroom, or offloaded to a dedicated audio-codec chip for best quality.

---

## RF platform trade study

The radio/SoC is **not decided**. Requirement: 2–8 nodes, full-duplex, ~8–16 kbps per
talker (symmetric), < 50 ms one-way, tens-to-few-hundred-meter helmet range, battery,
open toolchain, DSP headroom for AEC.

| Platform | Group-comms PHY | Usable rate | Many-to-many | On-chip AEC/codec | Cost | Openness | Fit |
|---|---|---|---|---|---|---|---|
| **ESP32-S3** | Wi-Fi / ESP-NOW | ~1 Mbps (256–512 kbps LR) | broadcast-native | esp-sr AFE (AEC+AGC+NS); SW Opus/LC3 | $2–4 | very open (Apache-2.0) | **Recommended default** |
| Nordic nRF5340 | BLE LE Audio (LC3) / ESB 2 Mbps | LC3 std; ESB 2 Mbps | awkward (see below) | FPU+DSP; ref uses ext. codec | $5–7 | open (Zephyr/NCS) | Best audio quality |
| SiLabs EFR32BG24 | proprietary 2.4 / LE Audio / BT Mesh | ~2 Mbps | proprietary/BT mesh | DSP + ML accel | $3–6 | source-available, small community | Strong silicon, weaker OSS mindshare |
| Nordic nRF52840 | ESB 2 Mbps | 2 Mbps | ESB star (1+≤8) | M4F — tight for LC3+AEC | $4–5 | very open | Viable, CPU marginal |
| Semtech SX1280 / LR1121 | LoRa / FLRC / GFSK | up to ~2 Mbps raw | none (bare transceiver) | none | $3–6 | open registers | **Control/sync sidechannel only** |

### Why ESP32-S3 is the default (not "because it's ESP")

It is the only low-cost option that bundles the radio, a dual-core DSP-capable CPU, **and a
shipping echo-cancellation front-end** (`esp-sr` AFE: AEC + AGC + noise suppression), under
a fully open Apache-2.0 SDK with the largest DIY community. ESP-NOW is broadcast-native, so
every node hears every slot — the natural substrate for a TDMA voice mesh. ~1 Mbps is ample
for 8 × 16 kbps streams.

### Why not LoRa / the ELRS "LR" chip for voice

ExpressLRS added the Semtech **LR1121** (dual-band) for band-selectable, redundant
cross-band *control* links — not for throughput. LoRa CSS cannot carry real-time voice
(seconds of airtime, half-duplex, duty-cycle limited). The SX1280's FLRC/GFSK modes have
the raw bitrate (up to ~2 Mbps) but no multi-access MAC and no audio codec, so at helmet
range they gain nothing over an integrated 2.4 GHz SoC. **Correct role for a Semtech LR
chip in this project: an optional low-rate, long-range control/PTT/presence sidechannel
(ELRS "Gemini" style), alongside the 2.4 GHz voice radio — never the voice carrier.**

### Why not Auracast / LE Audio as the mesh

LE Audio's LC3 codec and low-latency pipeline are attractive, but broadcast (Auracast/BIS)
is one-way and unacknowledged, and connected streams (CIS) are a master-managed star. A
single BLE radio cannot cleanly be a broadcast source *and* a synced sink to N other
uncoordinated broadcasters at once. Symmetric many-to-many full-duplex for equal peers is
not its model. LE Audio remains the right choice **if** audio-quality/standardization is
prioritized over a true peer mesh — accepting a master-helmet star topology.

---

## Porting layer

Goal: a **platform-independent core** and a **bounded per-platform port**, so exploring a
different SoC later (e.g. ESP32-S3 → nRF5340) reimplements only the port backends — the
protocol and audio-policy logic are untouched. This is the ExpressLRS target-abstraction
idea applied as an architecture rule.

**Platform-independent core** — no vendor SDK, no `#ifdef`:
- TDMA scheduler + slot state machine
- mesh routing: sequence-number dedup, TTL relay, listen-before-rebroadcast
- frame (de)serialization
- jitter buffer + packet-loss concealment
- binding-phrase → group UID → slot map / FHSS schedule / AES key derivation
- mixer + priority-duck policy

**Bounded port** — the only per-platform surface:

| Port | Responsibility | ESP32-S3 backend | nRF5340 backend |
|---|---|---|---|
| Radio | broadcast send/recv, channel/schedule | ESP-NOW | ESB / BLE |
| Clock & slot timer | monotonic µs clock, slot tick | esp_timer / GPTimer | Zephyr timer / RTC |
| Audio I/O | I2S capture / playback frames | I2S driver | I2S / nrfx |
| Echo / noise / AGC | AEC + NS + AGC on a frame | esp-sr AFE (software) | external codec / DSP |
| Config store | persist phrase / config | NVS | Zephyr settings |
| GPIO | PTT button, LED, priority line | gpio driver | nrfx gpio |
| Crypto / RNG | AES + entropy | mbedTLS / HW RNG | CryptoCell |

**Honesty about the boundary.** Two ports are substantial per-platform work, not thin
shims:
1. **Echo/noise port** — `esp-sr` is ESP-only. nRF needs an external audio codec or a
   different DSP library, so this is a real backend. This is the strongest argument for a
   dedicated hardware AEC codec, which makes echo cancellation platform-independent (see
   [Audio path](#audio-path-the-part-missing-from-the-original-draft)).
2. **Clock/slot-timer port** — TDMA timing is latency-critical and may need per-platform
   tuning even behind the interface.

The protocol core itself is genuinely portable; these two ports are where a platform swap
actually costs effort.

---

## Board targets

Pins are **not** hard-coded in the backends. `targets/board_*.h` holds one pin map per board;
the build selects it with `-DOMI_BOARD=<name>` (`mesh-node` sets `devkitc-digital` explicitly),
and `platform/esp32s3/` errors if no board is set — there is no default pin map, because a wrong
pin on the wrong board is a silent hardware failure.

The hardware BOM variants map onto the firmware like this — **the code axis is the audio
front-end, not the board**:

| Node variant | Pin map (`targets/`) | Audio backend | Rest of firmware |
|---|---|---|---|
| `devkitc-digital` (reference) | `board_devkitc_digital.h` | passive I2S — `audio_i2s.c` | — |
| `xiao-digital` | `board_xiao_digital.h` | **same** `audio_i2s.c` | *identical* |
| `devkitc-analog` | `board_devkitc_analog.h` | ES8388 codec — `audio_es8388.c` *(TODO)* | *identical* |

`devkitc-digital` and `xiao-digital` share **100% of firmware logic** — they differ only in the
pin header (and the LED type: RGB vs single-color). The one genuine new adapter is the **ES8388
codec backend** for the analog front-end (I2C register init + MCLK); until it exists, the digital
backend `#error`s if built for that board rather than driving codec pins as raw I2S. `core/`
(mesh, Opus, AEC policy, jitter, mixer) and the radio / clock / echo-noise ports are identical
across all three.

The **consumer link** is a separate MCU firmware (`consumer-link/`): one classic-ESP32 A2DP-sink
program covers both the WROOM-32 (devkitc variants) and the QT Py ESP32 Pico (xiao variant) —
both are classic ESP32 — differing only by the priority-out GPIO (22 vs 13); the I2S pins are
identical (26/25/27).

---

## MAC / protocol

### Build sequencing: incremental bring-up toward the mesh

The full self-healing TDMA + relay mesh (below) is the **primary goal**, not a deferred
phase. There is **no fixed deadline** (hobby project), so the plan optimizes for *reaching the
hard target and sustaining momentum*, not early delivery of a lesser product.

**Contention is not shipped as a product.** A minimal broadcast voice link is retained only
as **bring-up scaffolding** — it is step 0 of the mesh itself (voice frames must flow before
they can be scheduled into slots), so it is not hardened or polished.

**Most foundational work is shared and reused by the mesh regardless of MAC** — audio
pipeline, AEC, jitter buffer + concealment, crypto/auth, provisioning, HAL/ports, and the
host simulation harness. The only throwaway would be *robust contention scheduling*, which is
skipped.

Bring-up order, by risk (get something working early; leave silicon-only unknowns for last):

0. **Incoming board inspection** — before any firmware, verify each board is alive and honestly
   labelled: `tools/incoming-inspect.sh` (non-destructive chip/flash/eFuse read) then the
   matching `tools/smoke-tests/` app (S3 PSRAM + 2.4 GHz radio; ESP32 A2DP sink). esptool alone
   cannot confirm PSRAM or the radio — the smoke tests exist for exactly that gap.
1. **Minimal 2-node broadcast voice link** — proves the audio path and validates **AEC +
   concealment** early, independent of mesh complexity. Start **half-duplex PTT** (sidesteps
   the same-shell echo loop — the PTT button's dev-primary role), then add AEC to unlock
   full-duplex open-mic. Milestone: a **usable rider↔passenger intercom** (0.5 m, best-case
   RF — reliable), on dev-board/breadboard hardware. A real, rideable result.
2. **Mesh coordination in the host simulator, in parallel** — clock sync first (everything
   stands on it), then slots, then self-heal; stress-tested with simulated node drops and
   beacon-master failover. No hardware; the research-grade parts iterate cheaply.
3. **Merge** — port the sim-validated coordination onto the working audio substrate.
4. **Hardware-only unknowns last** — soft-TDMA jitter on ESP-NOW, real-time CPU budget with
   audio + AEC + mesh on both S3 cores. Sim cannot answer these; hardware must.

This is not "phase 1 product then phase 2 product" — it is the natural incremental bring-up
of the mesh itself. The mesh is the only deliverable; the steps are engineering milestones.

> **Note on the near-term personal use case** (2–3 bikes, ≤3 talkers, close-proximity city):
> contention alone would technically suffice for it, and relay/self-heal buys little at that
> scale. The mesh is pursued because it is the project's reason to exist (open, interoperable
> mesh on budget hardware), not because this rider's own rides require it. That is a
> deliberate, eyes-open choice — recorded so it is not mistaken for over-engineering.

### TDMA slots, borrowed from ExpressLRS

The multi-talker contention problem (several riders keying up on a shared half-duplex
channel) is the core failure of naive flooding meshes. ExpressLRS solves the analogous
problem with a **time-synchronized schedule** both ends derive from a shared seed. Applied
here:

- A master node emits a periodic **sync beacon**. Each node transmits voice only in its
  assigned **slot**. Every node receives every slot (broadcast PHY). Result: collision-free,
  bounded-latency, full-duplex for a fixed small roster.
- **Hop-limited relay** extends reach to stragglers: a node rebroadcasts a packet with
  `ttl > 0`, decrementing it, with sequence-number dedup and listen-before-rebroadcast
  (the Meshtastic managed-flooding technique). TDMA for the core group; flooding only for
  range extension.
- Clock sync across nodes uses the beacon; ESP32 timers are adequate for millisecond slots.
  Broadcasts are unacknowledged — rely on FEC + packet-loss concealment, not retransmit
  (retransmit adds unbounded jitter to voice).

### Group formation from a binding phrase

Following ExpressLRS's binding-phrase model, but fixing its security gap:

```
passphrase ──▶ hash ──▶ group UID ──┬──▶ TDMA slot map
                                     ├──▶ FHSS / channel schedule
                                     └──▶ AES key   (ELRS uses the hash only for collision
                                                      avoidance; here it also encrypts)
```

Riders join a private, encrypted group by typing the same phrase. No manual channel
selection. Different phrase → different schedule → non-interfering coexisting groups.

The key derived here is primarily an **authentication / admission-control** mechanism (the
protocol is public, so the shared secret is what keeps strangers from injecting audio),
with confidentiality as a secondary benefit. Threat model and crypto construction:
`security.md`.

The phrase is entered over a **SoftAP captive portal** (ELRS-style), triggered by a
deliberate **long-press of the PTT button** — no app or cable. Manual-only (no auto-timeout
into config, unlike ELRS's 1:1 model, since "no peers yet" is a normal mesh transient). See
`security.md` → Provisioning.

### Voice frame

**Payload is ~20 ms (~40–60 bytes), not 240.** 240 bytes at 16 kbps is ~120 ms of audio in one
packet — that alone exceeds the latency budget this project is built around, before the radio,
the jitter buffer or the codec have spent anything. **The `ttl` hop limit is not optional
either:** without it, a relayed packet loops the mesh forever.

```c
typedef struct __attribute__((packed)) {
    uint8_t  originator_id;   // transmitting node
    uint32_t sequence_num;    // for dedup; restarts at 0 each boot — hence `session`
    uint16_t session;         // random per boot: reconnect after a reboot + AEAD nonce
                              // uniqueness across boots
    uint8_t  ttl;             // hop limit — decrement per relay, drop at 0
    uint8_t  payload_len;     // Opus/LC3 bytes following
    uint8_t  opus_data[80];   // ~20 ms frame — NOT 120 ms; see above
} mesh_voice_packet_t;        // fits ESP-NOW 250-byte payload with headroom
```

`session` was added after a bench finding: a rebooted node's seq restarts at 0, which the
receiver's replay window reads as a flood of stale frames — the node stayed **muted at every
receiver** until its seq climbed past the pre-reboot high-water mark. The same restart also
reused AEAD nonces under the (phrase-derived, reboot-surviving) group key. One field fixes
both; see `core/include/omi/dedup.h` and `security.md` → Nonce.

(Exact field widths and framing are PHY-dependent and finalize when the platform is locked.
The serialized wire header is 9 bytes — `core/include/omi/voice_frame.h` is authoritative.)

---

## Competitive comparison

| | Cardo Packtalk (DMC) | Sena Mesh (50S) | Maxto M6s / budget "mesh" | ExpressLRS (model, not a product) | This project (target) |
|---|---|---|---|---|---|
| Group-comms radio | dedicated 2.4 GHz mesh | dedicated 2.4 GHz mesh + dual BT | **Bluetooth** group, dual BT 5.0 (no mesh radio) | 2.4 GHz LoRa/FLRC (control) | dedicated 2.4 GHz (ESP-NOW, proposed) |
| Topology | self-healing, 15 riders | self-healing, 24 (group) | mesh-over-BT; self-heal/ceiling unverified | TX↔RX star | self-healing, 2–8 |
| Range bike-to-bike | ~1.6 km | ~2 km | 1000 m claimed (real-world unverified) | km (control only) | tens–few hundred m |
| Echo/noise DSP | yes (JBL DSP) | yes (Advanced Noise Control) | basic (CVC) | n/a | mandatory (esp-sr AFE / ext codec) |
| Codec | wideband proprietary | proprietary | SBC/mSBC | n/a | Opus/LC3 ~16 kbps |
| Openness | closed | closed | closed | **GPL, open** | **GPL / CERN-OHL-S, open** |
| Interop | Cardo only | Sena only | none | universal | open documented protocol |
| Price (single) | $290–460 | $199–339 | $43–90 | ~$20–40 hardware | DIY BOM |

**Where this project can win:** openness, an interoperable documented protocol (no
commercial vendor offers this), repairability (standard replaceable cells vs. glued
500 mAh), firmware updatability, and real self-healing routing. **Where it cannot:** unit
price, retail polish, out-of-box support, and certified reliability. Budget honesty about
that split is a project principle — see the ExpressLRS-vs-Crossfire precedent, where the
open project won on price/openness/iteration but the incumbent kept the turnkey experience.

---

## Prior art & reuse

No maintained open-source project does the whole thing — a self-healing 2–8 node ESP-NOW
voice mesh with a modern codec, conversational latency, and multi-talker mixing. Existing
projects are flat broadcast / point-to-point over ESP-NOW (no routing), LoRa-based (too slow
/ duty-cycle-limited for live duplex), or WiFi-infrastructure-dependent. **The coordination
layer is the genuine gap.** The audio/radio primitives are commodity — adopt, don't rebuild.

| Project | License | Role for us |
|---|---|---|
| [atomic14/esp32-walkie-talkie](https://github.com/atomic14/esp32-walkie-talkie) | MIT | ESP-NOW transport + I2S capture/playback scaffold — phase-1 base |
| [pschatzmann/arduino-audio-tools](https://github.com/pschatzmann/arduino-audio-tools) + [arduino-libopus](https://github.com/pschatzmann/arduino-libopus) | GPL-3.0 / BSD (libopus) | Opus-over-ESP-NOW pipeline — **evaluated, not adopted**; we link `esp-opus` (libopus) directly |
| [tanakamasayuki/PCMFlow722](https://github.com/tanakamasayuki/PCMFlowG722) | MIT | proven compressed voice over ESP-NOW (G.722, 20 ms frames) — framing ref / lighter-CPU option |
| [sh123/esp32_opus_arduino](https://github.com/sh123/esp32_opus_arduino), [drowe67/codec2](https://github.com/drowe67/codec2) | GPL-3.0 / LGPL-2.1 | Opus & Codec2 ESP32 builds |
| [QMESH](https://hackaday.com/2021/06/06/qmesh-lora-mesh-networked-voice-communications/) | — | only TDMA/synchronized-flooding voice-mesh prior art (LoRa) — MAC design lessons |
| [Meshtastic audio module](https://meshtastic.org/docs/configuration/module/audio/) | GPL | Codec2 over 2.4 GHz SX128x — codec/I2S integration reference |

**What we build (the differentiation):** the mesh coordination layer — TDMA slotting /
managed flooding over ESP-NOW, node join/leave + self-heal for 2–8 nodes, jitter buffer,
multi-talker mixing — plus the dual-MCU split. None of this is open-sourced anywhere.

**Confirms earlier calls:** LoRa for helmet voice is a dead end — the one open helmet
project that tried it ([Helmet-Intercom-BLE-RF](https://github.com/itsprizrak/Helmet-Intercom-BLE-RF))
failed on exactly that ("LoRa can't handle the audio streaming"). Opus at conversational
latency is CPU-tight on ESP32, so audio/codec/AEC pins to one S3 core and mesh to the other,
with G.722/Codec2 as lighter fallbacks.

**Collaboration over competition:** sh123 (ESP32 Codec2/Opus), Phil Schatzmann (audio-tools
/ Opus-over-ESP-NOW), Meshtastic audio + QMESH author (mesh-voice protocol lessons).

**Licensing note.** *Corrected 2026-07-14. This note previously claimed `arduino-audio-tools`
was a GPL-3.0-only dependency that "pins the firmware to GPLv3", and that going permissive
would require replacing it with a direct libopus integration. Both were wrong: no such
dependency was ever adopted, and the direct libopus integration it described as hypothetical
is what actually shipped. The note was labelled "verified" and had not been.*

**What is actually linked** (resolved from `mesh-node/main/idf_component.yml`):

| Component | License | GPLv3-compatible? |
|---|---|---|
| `esp-opus` (upstream libopus) | BSD-3-Clause | yes |
| `esp-dsp` | Apache-2.0 | yes |
| `cJSON` | MIT | yes |
| `dl_fft` | MIT | yes |
| **`esp-sr`** (AEC) | **"ESPRESSIF MIT License"** | **no — see below** |

None of the reuse candidates in the table above were vendored. **No GPL-licensed dependency
is linked**, so GPLv3 is a deliberate choice, not a consequence: copyleft keeps forks open
against the closed-silo incumbents this project exists to counter, and GPLv3's anti-tivoization
(section 6, User Products) enforces the repairability the project sells — a vendor shipping
this firmware must let users reflash it. Interoperability comes from the spec being open
(docs are CC-BY-SA); anyone may implement the protocol clean-room without touching this code.

**The one conflict: `esp-sr`.** Despite the name, the "ESPRESSIF MIT License" is not MIT — it
grants permission only *"for use on all ESPRESSIF SYSTEMS products"*. That field-of-use limit
is the kind of further restriction GPLv3 section 10 forbids imposing on a recipient. A
**section 7 additional permission** resolves it — see [`LICENSE-EXCEPTION.txt`](LICENSE-EXCEPTION.txt).

**It is scoped to one port, not to the firmware.** `esp-sr` is declared in
`platform/esp32s3/idf_component.yml`, **not** in `core/idf_component.yml` — the portable core
depends on esp-opus (BSD) alone and needs no exception. Echo cancellation is a *port* with more
than one implementation, and you are not obliged to use ours:

1. **Supply your own AEC** behind the echo/noise port (`core/include/omi/ports.h`). No `esp-sr`,
   no exception.
2. **Use a hardware audio-codec/AEC device** with a thin backend over it — the project's stated
   endgame, which removes the least-portable port and this exception with it.
3. **Run without AEC.** A real option, not a degraded one, wherever the echo path is weak or
   absent: push-to-talk / half-duplex never opens the loop, and physically separated mic and
   speaker (a car install, an open-face helmet with earbuds) may not need cancellation at all.
   AEC is mandatory for the **default** configuration — full-duplex open-mic, speaker and mic in
   one helmet shell — not for every configuration.

**Selecting a backend** (verified 2026-07-14 by building both):

```
idf.py -DOMI_AEC=espsr build   # default — links esp-sr, relies on the permission
idf.py -DOMI_AEC=none  build   # links NO esp-sr — permission not needed
```

The split is structural, not a `#ifdef`: `platform/esp32s3_espsr` is a separate component
carrying the dependency, so `none` never adds that directory and never resolves `esp-sr`.
Verified: the `espsr` image carries 4 `aec_*` symbols, `none` carries **0**, and
`espressif__esp-sr` is absent from the `none` build's component list entirely (image is 56 KB
smaller). `none` is for **PTT/half-duplex or physically separated transducers** — it will feed
back on full-duplex open-mic in one shell, and the build prints a warning saying so.

**Re-verify a dependency's license before vendoring it** — and check the one you already have.
The false claim above was load-bearing: by asserting a dependency forced the license, it meant
nobody ever examined the dependency that actually conflicts with it.

**Re-verify a dependency's license before vendoring it** — and check the one you already have.
The false claim above was load-bearing: by asserting a dependency forced the license, it meant
nobody ever examined the dependency that actually conflicts with it.

---

## Hardware

BOM and pin mapping finalize once the platform is locked. Reasonable prototype choices for an
ESP32-S3 build:

- **Mic:** INMP441 (I2S MEMS)
- **Amp:** MAX98357A (I2S class-D)
- **Consumer link:** separate Bluetooth SoC (e.g. ESP32-WROOM) as A2DP/HFP sink
- **Priority signalling:** single active-LOW GPIO, consumer SoC → mesh SoC
- **Battery:** replaceable standard LiPo / 18650 — a repairability differentiator, not a
  glued cell

An optional dedicated audio-codec/AEC chip (mirroring Cardo/Sena) is the path to best audio
quality if software AEC on the main SoC proves insufficient.

---

## Licensing & regulatory

- **Firmware:** GPLv3
- **Hardware** (schematics, PCB, board definitions): CERN-OHL-S
- **Docs, STL enclosures:** CC-BY-SA
- **Project name/brand:** "Voxroam" is the project's mark, **unregistered — no trademark
  application has been filed** (a knock-out search found no conflicting VOXROAM mark, but the
  VOX- field is crowded and formal clearance in the comms/electronics classes has not been
  done). The intent is the ExpressLRS model — code is open, the official mark is controlled so
  "official" builds stay identifiable — but that is an intent, not a registration, and this line
  will say so until one exists.
- **Other people's marks.** Cardo, Packtalk, Sena, Maxto, TBS, Crossfire, ExpressLRS and any
  other product names here are **trademarks of their respective owners**. This project is **not
  affiliated with, endorsed by, or sponsored by any of them.** They are named only to say what
  this project is and is not — you cannot describe an open alternative to Cardo DMC without
  naming Cardo DMC, and the ExpressLRS lineage is credit, not a claim of association.

  Two rules follow, and they are the ones that keep this honest rather than merely legal:
  **their names, never their logos or branding** — the word is what identifies the product; the
  trade dress is theirs. And **claims about them stay factual and checkable.** Every comparison
  here is architecture (a dedicated mesh radio vs. a Bluetooth group — verifiable from published
  specs), never a performance number we have not measured ourselves. Where a plausible failure
  mode is *unverified*, this repo says so rather than asserting it — see the Maxto note above.
  That is a house rule about honesty; that it also happens to be the difference between a
  comparison and a libel is a bonus, not the reason.

**Regulatory reality — read before distributing hardware.** A 2.4 GHz transmitter you
build for yourself is one thing; hardware or assembled units you *distribute* fall under
FCC Part 15 (US) / RED CE (EU) and require testing/certification. An open project ships
firmware and designs, not certified radios — builders are responsible for compliance in
their jurisdiction. `WIFI_PROTOCOL_LR` and any custom PHY/power settings have regulatory
implications.

**Safety.** This is rider safety equipment. Audio failure modes (feedback, dropout,
latency spikes) are a distraction hazard. No warranty; document known failure modes
honestly rather than hiding them behind optimistic specs.

---

## Roadmap

1. **Point-to-point** — ~~two nodes, one bidirectional voice link~~ **done.** Built on a
   vendor-SDK-free core with `esp-opus` (libopus) linked directly — neither
   atomic14/esp32-walkie-talkie nor arduino-audio-tools was adopted as the base, contrary to
   the plan this line used to describe.
2. **2–8 mesh** — TDMA slots + sync beacon + binding-phrase grouping; hop-limited relay.
   **Relay/self-heal is unbuilt** (needs 4+ boards); two-node voice is validated.
3. **Consumer link** — Bluetooth A2DP/HFP sink + GPIO priority ducking.
4. **Tooling** — WebSerial flasher + configurator (set binding phrase in a browser, no
   toolchain), following the ExpressLRS adoption model.
5. **Hardware ecosystem** — JSON board/target definitions so one firmware runs across DIY
   builds and, eventually, vendor boards.

---

## Repository structure (planned)

```
firmware/
  mesh-node/            # group-comms radio + voice DSP + mixer + TDMA MAC
  consumer-link/        # Bluetooth A2DP/HFP sink + priority signalling
  targets/              # board pin-map headers (board_*.h, selected by -DOMI_BOARD)
hardware/
  schematics/           # KiCad + PDF
  enclosure/            # STL helmet mounts
tools/
  web-flasher/          # WebSerial flash + binding-phrase config
  incoming-inspect.sh   # per-board bench inspection (chip/flash/eFuse, non-destructive)
  bench-provision.sh    # inject binding phrase into NVS over USB (no captive portal)
  smoke-tests/          # standalone silicon bring-up: S3 PSRAM+radio, ESP32 A2DP sink
  BRINGUP-CHECKLIST.md  # per-board procedure: inspect -> smoke test -> ready for firmware
docs/
```

## License

- **Firmware** (all code): **GPL-3.0-only** — see [`LICENSE`](LICENSE), plus a section 7
  additional permission for the `esp-sr` echo/noise backend in
  [`LICENSE-EXCEPTION.txt`](LICENSE-EXCEPTION.txt). GPLv3 is a **deliberate choice, not a
  dependency's consequence** — no GPL-licensed dependency is linked. Rationale and the full
  resolved dependency set: [Prior art & reuse](#prior-art--reuse) → Licensing note.
- **Documentation** (`docs/`, `*.md`): **CC-BY-SA-4.0** — see [`LICENSE-docs.txt`](LICENSE-docs.txt).
- The project **name is the project's mark — unregistered**, no application filed. A quality
  signal, not a restriction on the code. See Licensing & regulatory above.
