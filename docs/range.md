# Range & RF — realistic expectations

Honest ESP-NOW range numbers for the mesh, and the one firmware knob that changes them. Ties
to `CLAUDE.md` → Hard constraints ("range vs. bitrate is a physical law"). Report the numbers
here, not the 1 km on a competitor's box.

## Expected line-of-sight range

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

116 dB is ~1.5–2 km in *true free space*, but ground reflection and fade at bike height pull
the realistic figure down to the ~450 m above. The dominant lever is **receiver sensitivity**
(set by bitrate), not transmit power — which is exactly the range-vs-bitrate law.

## The LR-mode knob (firmware)

`platform/esp32s3/radio_espnow.c` currently uses the **standard** protocol, so today's range is
the ~200–350 m row. To get the ~450 m row:

```c
esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_LR);   /* on every node */
```

Trade-offs:
- LR is **ESP-to-ESP only** — a phone/laptop cannot hear an LR link (irrelevant for the mesh).
- Lower PHY rate (~250 kbps). The voice budget (8 × 16 kbps ≈ 128 kbps aggregate) still fits,
  but with less headroom than standard rate — hence "expose a bitrate/latency-vs-robustness
  setting" rather than hard-coding one.
- Regulatory: LR and any power/PHY change have EIRP implications — see below.

Defer flipping this until range tuning; standard rate is fine (and more compatible) for
bring-up and short-range tests.

## Antenna & placement (the free levers)

- **External omni**, not a PCB antenna, and **not directional** — riders move relative to each
  other, so a directional patch is useless. An ELRS-type 2.4 GHz dipole (~2–3 dBi) is right.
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

2.4 GHz is unlicensed ISM with an **EIRP cap** (TX power + antenna gain), region-specific
(often ~20 dBm / 100 mW in stricter regions; verify local Kominfo/Postel rules). A large PA
can exceed the cap — illegal, and this is type-approvable rider-safety gear, not a pirate
transmitter. The bare S3 + a modest omni generally stays within typical caps.

## The real range extender is the mesh, not the PA

Don't rely on a single 450 m hop reaching everyone. Riders **relay** for each other, so the
group spans further than any one link and self-heals when someone drops behind an obstruction
and reappears — within the hop-limited, latency-bounded design. Range is "as long as the chain
stays connected," not a single-radio number.
