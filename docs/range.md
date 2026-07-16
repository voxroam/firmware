# Range & RF — realistic expectations

Honest ESP-NOW range numbers for the mesh, and the one firmware knob that changes them. The
governing constraint: **range vs. bitrate is a physical law** — on unlicensed low power you
cannot have both long range *and* voice bitrate; every range figure here is best-case
line-of-sight. Report the numbers here, not the 1 km on a competitor's box.

## Expected line-of-sight range

> **None of these are measured.** All figures below are link-budget estimates; **no field range
> test has been run to date.** Treat them as design targets, not results.

Bare ESP32-S3 (native ~19–20 dBm, **no external PA/FEM**) + a decent external omni antenna +
good placement:

| Setup | Expected LOS |
|---|---|
| Ordered kit, **standard rate** (802.11 b/g/n) — *what the firmware does today* | ~200–350 m |
| Ordered kit, **LR mode** (`WIFI_PROTOCOL_LR`) — one-line change | ~**450 m** |
| + external FEM (not ordered; EIRP-capped; optional) | marginally more / better margin |
| any of the above, **real riding** (body-shadow, traffic, curves) | ~**100–250 m** |

**450 m needs no FEM** — it comes from the external antenna + placement + LR mode's better
receiver sensitivity, not from more transmit power.

## Why (link budget)

```
TX power     ~19 dBm  (S3 native, no PA)
+ TX antenna  +3 dBi  (decent omni)
+ RX antenna  +3 dBi
− RX sens    −(−106 dBm)  ← LR mode sensitivity (standard rate is ~−96 dBm → less range)
= ~131 dB, minus ~15 dB real-world fade margin ≈ 116 dB usable path loss
```

In *true free space* 116 dB is **≈ 6 km** (FSPL at 2.4 GHz = 100.2 + 20·log10(d_km); 116 dB ⇒
d ≈ 6.2 km — 1.5–2 km would only be ~104–106 dB). Ground reflection, body shadow and fade at
bike height pull the realistic figure all the way down to the ~450 m above. That gap is **more
than a decade of distance**, which is the point: the free-space budget is nearly useless as a
range predictor here, and the honest number is the measured-regime one, not the budget one.
The dominant lever is **receiver sensitivity**
(set by bitrate), not transmit power — which is exactly the range-vs-bitrate law.

## The LR-mode knob (firmware)

`platform/esp32s3/radio_espnow.c` currently uses the **standard** protocol, so today's range is
the ~200–350 m row. To get the ~450 m row:

```c
esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_LR);   /* on every node */
```

Trade-offs:
- LR is **ESP-to-ESP only** — a phone/laptop cannot hear an LR link (irrelevant for the mesh).
- **Lower PHY rate (~250 kbps) — and at 8 nodes this does *not* fit.** Comparing 128 kbps of
  payload against a 250 kbps PHY is the wrong comparison: it ignores **airtime**. The mesh sends
  many small frames, and each one pays full PHY time regardless of how little it carries.
  8 nodes × 50 fps = **400 frames/s** on the channel; each frame ≈ 60 B Opus + ~50 B headers
  ≈ 880 bits ⇒ **~3.5 ms** of airtime at 250 kbps ⇒ 400 × 3.5 ms ≈ **1.4 s of airtime per
  second — over 100% channel utilization**, before preamble, DIFS and backoff. The same
  arithmetic at standard rate (~1 Mbps) is ~0.9 ms/frame ⇒ ~35% utilization, which is why the
  channel holds there.
  ⇒ **At LR the binding constraint is airtime on many small frames, not bitrate.** LR at 8 nodes
  is **untested and predicted to saturate**; all of `tdma-jitter.md`'s load sweep ran at
  **standard rate**, so none of its "no saturation cliff" result transfers to LR. LR may still
  suit small groups — unmeasured. This is why the design "exposes a bitrate/latency-vs-robustness
  setting" rather than hard-coding one.
- Regulatory: LR and any power/PHY change have EIRP implications — see below.

Defer flipping this until range tuning; standard rate is fine (and more compatible) for
bring-up and short-range tests.

## Antenna & placement (the free levers)

- **External omni**, not a PCB antenna, and **not directional** — riders move relative to each
  other, so a directional patch is useless. A **2.4 GHz dipole (~2–3 dBi) on U.FL** is right;
  check the band, since 5.8 GHz parts share the same connector and look identical.
- **High and clear** — top of the helmet or a top-case, above the rider's body, away from
  metal and the battery ground plane.
- **Vertical** — a vertical omni radiates strongest toward the horizon (other riders). Laid
  sideways it loses gain where you need it.
- Both bikes at **similar antenna height** maximizes the LOS budget.

## What collapses it in real riding

The bench number and the road number diverge because of obstruction, not distance:
- **Your own body shadows a rider directly behind you** — 2.4 GHz doesn't bend around a torso,
  so a bike 300 m *behind* can drop while one 300 m to the *side* holds.
- **Any vehicle between bikes** adds 10–30 dB instantly.
- Curves and terrain break LOS.

A bigger PA does **not** fix these — they're obstruction-limited, not power-limited.

## EIRP / legal

2.4 GHz is unlicensed ISM with an **EIRP cap** (TX power + antenna gain). ETSI and Kominfo are
both **20 dBm EIRP** at 2.4 GHz. A large PA can exceed the cap — illegal, and this is
type-approvable rider-safety gear, not a pirate transmitter.

**The budget above is already over that cap.** 19 dBm conducted + 3 dBi antenna ≈ **22 dBm
EIRP**, i.e. ~2 dB above a 20 dBm limit — the bare S3 with a modest omni does **not** clear it
by itself. To comply, conducted power must back off ~2–3 dB (`esp_wifi_set_max_tx_power()`) or
the antenna gain must be reduced; backing off TX power also shortens the range figures above.

No compliance claim is made here: this is arithmetic on datasheet numbers, **not a measurement**.
Actual EIRP is unverified — it needs a calibrated conducted-power and radiated measurement, and
the applicable limit must be confirmed per target region before any type approval.

## The intended range extender is the mesh, not the PA — **planned, not built**

> **Planned, not built.** Hop-limited relay is the design's range answer; it is **unimplemented
> and untested**. No relay code, no hop-limit and no self-heal exists in the firmware today
> (see `tdma-jitter.md` → the mesh routing question). Testing it needs **4+ boards** in a
> deliberately non-fully-connected topology; the bench currently has one healthy S3. Nothing
> below is a property of the shipping firmware.

The *intent*: don't rely on a single 450 m hop reaching everyone. Riders would **relay** for
each other, so the group spans further than any one link and re-routes when someone drops behind
an obstruction and reappears — within a hop-limited, latency-bounded design. Range would then be
"as long as the chain stays connected," not a single-radio number.

Until that is built and measured, **the honest range of the system is the single-hop number
above** — itself an estimate, not a measurement.
