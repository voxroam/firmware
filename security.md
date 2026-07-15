# Security — group authentication & voice encryption

Scope: the crypto that protects the 2.4 GHz voice mesh. The consumer Bluetooth link
(ESP32-WROOM A2DP/HFP) uses standard Bluetooth pairing/security and is out of scope here.

## Threat model

This is a **published, interoperable protocol** — the entire spec is open, so anyone can
build a compliant radio. That fact, not the sensitivity of the audio, sets the threat model.

**Primary threat — injection / hijack (integrity & admission).** An attacker in RF range
running a compliant radio, with no shared secret, could otherwise:

- inject audio into a group — noise, sounds, or speech played directly into a rider's
  helmet at speed (a startle/distraction hazard on safety equipment, not a privacy nuisance);
- spoof an originator, replay captured frames, or DoS the TDMA slot map / beacon.

Defeating this is the reason the crypto exists.

**Secondary benefit — confidentiality.** Encryption keeps banter from being trivially
received by any nearby radio. This is a byproduct, deliberately **not** the design driver:
the content is low-value, and the attacker must be in short RF range (~450 m best-case
line-of-sight, far less through body/obstacles) at the time. We do **not** design for
offline-capture resistance, nation-state adversaries, or long-term secrecy.

**Consequence — the key's real job is authentication, not secrecy.** We right-size the
construction to that: strong enough to reject unauthenticated packets and gate group
admission; not gold-plated for a secrecy threat we don't have.

### Explicit non-goals

- **Forward secrecy.** A static group key means a leaked phrase decrypts past captures.
  Accepted — same model as a WiFi PSK. Per-session ephemeral key exchange would break the
  "type a phrase, no pairing handshake" join UX for a threat we've deprioritized.
- **Resistance to a determined offline attacker** who has both ciphertext and the will to
  brute-force a low-entropy phrase for someone's ride chatter.
- **Traffic-analysis / metadata hiding.** Slot timing and packet cadence remain observable.

## What the binding phrase does — and does not do

Group formation follows ExpressLRS's binding-phrase model (see `README.md` → Group
formation): one phrase → hash → group UID → TDMA slot map + FHSS/channel schedule + key.

ELRS's binding phrase is **not** an anti-sniff mechanism — ELRS transmits in the clear. The
phrase gives a private UID + hop sequence, which is **obfuscation** (collision avoidance,
harder passive capture), not confidentiality or authentication. Mapping which layer buys
what:

| Derived from phrase | Buys | Security value |
|---|---|---|
| TDMA slot map | group coexistence / collision avoidance | none (obfuscation) |
| FHSS / channel schedule | harder passive capture | weak — coarse (few 2.4 GHz channels); a hop-following or wideband sniffer defeats it |
| **Group key (AES)** | **admission control + integrity + confidentiality** | this is the mechanism |

The slot/hop obfuscation is defense-in-depth. The **key** is the actual authentication and
anti-sniff layer — this is where we diverge from ELRS, which stops at obfuscation.

## Is it affordable on the hardware?

Yes — encryption is effectively free relative to the audio path.

- ESP32 (original WROOM and S3) has a **hardware AES accelerator**. Encrypting one 20 ms
  voice frame (~40–60 bytes ≈ 3–4 AES blocks) costs single-digit microseconds against a
  20,000 µs (20 ms) frame budget — under 0.1%.
- The CPU cost that matters is the **AEC (esp-sr AFE)** and **Opus encode at 20 ms** — the
  reason audio/codec/AEC pin to one S3 core and mesh to the other. Those exist with or
  without crypto; AES rides in the mesh path and does not move the budget.
- Caveat: AES-**GCM**'s GHASH is not HW-accelerated on the original ESP32 (software in
  mbedTLS). Still microseconds for 60 bytes. **AES-CCM** or **AES-CTR + a short MAC** avoids
  GHASH entirely and is the preferred construction here.

Do not drop encryption to save CPU — there is no CPU to save.

## Construction

Right-sized to authentication, not secrecy. Details finalize with the platform; the shape:

1. **Key derivation.** Group key = `KDF(phrase, group_salt)`. Use a **stretching KDF**
   (PBKDF2 / scrypt) with a moderate iteration count — enough that the key is not a bare
   `hash(phrase)` (which is offline-brute-forceable in seconds), not maxed for a secrecy
   threat we don't hold. `group_salt` is deterministic (derived from the phrase/UID) so all
   nodes reach the same key with no exchange. One-time cost at join.

2. **AEAD, not raw AES.** **AES-CCM**, or **AES-CTR + MAC** (encrypt-then-MAC). The **auth
   tag is the anti-injection mechanism** — it is what rejects an unauthenticated or tampered
   packet. Raw AES-CTR/CBC alone (no tag) does **not** meet the primary threat and is not an
   option.

3. **Truncated tag.** A full 16-byte tag on a ~40–60-byte frame is 25–40% overhead inside
   the 250-byte ESP-NOW payload. Use a **truncated tag (8 bytes)** — a deliberate
   payload-vs-forgery-resistance tradeoff, adequate for this threat model. This is a chosen
   value, not a silent default; document the width where it is set.

4. **Nonce = `originator_id` ‖ `sequence_num` ‖ `session`.** The voice frame carries all three
   fields (`README.md` → Corrected voice frame); combine them into the AEAD nonce. Both
   additions to the bare seq are **required**, not optional:
   - The **originator**: with one *shared* group key across all senders, seq alone would let two
     nodes that both send seq N reuse a nonce under the same key.
   - The **session** (random per boot): seq restarts at 0 on every reboot, so a node that
     rebooted would otherwise re-seal *new* audio under nonces it had already used with the same
     key. The group key is derived from the binding phrase and therefore survives the reboot —
     making this the realistic nonce-reuse path, not the 32-bit counter rolling (at 20 ms/frame
     that takes ~2.7 years of continuous transmit; on approaching rollover the node **rekeys or
     signals**, it does not wrap silently).

   Nonce reuse breaks CCM — it voids confidentiality *and* integrity. With both fields the nonce
   is unique per (key, node, boot, frame). (Implemented in `core/src/crypto.c` as a 12-byte
   nonce: `originator(1) ‖ seq_le(4) ‖ session_le(2) ‖ zero-pad`.)

   **The session is not a secret and not authentication.** It is a plaintext stream tag whose
   only job is uniqueness; an attacker can read it and forge one, but cannot produce a valid tag
   for it without the key. Its second job is liveness — see `core/include/omi/dedup.h`: a
   changed session tells a receiver "this sender rebooted, its seq restarted" instead of the
   receiver's replay window muting the node until seq climbed past the old high-water mark.
   Adoption of a new session is gated on `OMI_DEDUP_SESSION_SWITCH` consecutive frames, which
   **raises the cost of a cross-session replay without closing it** — an attacker who replays a
   captured burst can still force a window reset and re-play that session. Closing that needs a
   monotonic counter in NVS or a join handshake; neither is built (see Not covered, below).

5. **Application-layer, over broadcast.** ESP-NOW's built-in AES-128-CCM covers **unicast
   encrypted peers only** (and a small peer cap); **broadcast frames are always sent
   unencrypted**, and this mesh is broadcast-based. Encryption therefore wraps the Opus
   payload **before** `esp_now_send` — not via ESP-NOW peer encryption.

## Provisioning — how the binding phrase gets in

The node has one physical control (PTT) and no keyboard, so the phrase is entered over a
**SoftAP captive portal**, following ELRS's WiFi-config model. The ESP32 serves an AP
(`AP`/`AP+STA` mode is native to the ESP32), a phone joins it, and a browser page
sets the phrase, which is stored to NVS. No app, no cable, no QR.

Decisions (differ from literal ELRS where the topology/threat model forces it):

1. **Manual entry only — long-press PTT enters provisioning.** ELRS auto-enters WiFi config
   when a 1:1 RX cannot find its bound TX. That is wrong here: in a 2–8 mesh, "no peers yet"
   is a normal transient (first to power on, or briefly out of range), not a bind failure.
   There is **no auto-timeout into config** — only a deliberate long-press.

2. **Config mode takes the node off the voice mesh, and must be an explicit, signalled,
   hard-to-trigger state.** Running the AP pulls the node out of the ESP-NOW mesh while
   provisioning (done at rest, not mid-ride). Requirements: a **distinct LED state**
   (AP/config ≠ searching ≠ joined — no silent default), and **long-press only**, clearly
   separated from any press/hold PTT use so it cannot be entered accidentally at speed.

3. **AP protection is procedural, not cryptographic (accepted tradeoff).** The page behind
   this AP sets the group key, so the AP is sensitive. We do **not** ship a hardcoded shared
   AP password — that would be a default secret (ELRS's `expresslrs`) that becomes de-facto
   public, violating the project's no-default rule. Instead provisioning safety rests on it
   being a **brief, physically-supervised, at-rest** operation: short threat window, node
   stopped, LED shows the AP is active so an unexpected AP is noticed. Residual risk — a
   party in WiFi range during that window — is **accepted for now**. A per-device AP
   credential is deferred (no screen to surface a random password cleanly); revisit if a
   better idea appears.

**Home is the primary provisioning path — this is the rationale for §3.** Provisioning and
joining are decoupled: a rider sets the phrase at home (long-press → portal → stored to
NVS), then arrives at the meeting point already configured and the mesh forms on power-on
with no pairing step. Home is exactly the private, supervised, at-rest environment §3
assumes, so the accepted residual risk is near-nil for the normal flow. **Roadside SoftAP
provisioning is the exception** (adding an unconfigured rider ad-hoc), and only *that*
exception runs the portal in a public place — which is why the procedural tradeoff is
reasonable rather than merely tolerated.

**Typo recovery — exception, explicit, user-initiated.** A phrase mistyped at home derives a
*different* group, so the node **never joins** — surfaced immediately by the join-state
indication (Searching vs. Joined; see the status-LED states in the [hardware repo's digital-node wiring](https://github.com/voxroam/hardware/blob/main/schematics/devkitc-digital/wiring.md)
and the production audio cues noted there), never silent dead air. The
remedy is to **re-provision on the spot** via the same portal, accepting the weaker
public-place privacy for that one exceptional session. This is a surfaced error + deliberate
user action, not a silent software fallback — consistent with the no-silent-default rule.

**Default provisioning method: binding phrase via the SoftAP web configurator.** This is the
single supported path for now.

**Deferred: button / OTA bind (ELRS-traditional, Cardo-DMC / Sena-Group-Mesh style).**
Considered and held off, not rejected on principle. It is the consumer-familiar UX (all of
Cardo/Sena/Maxto use button-initiated, proximity-trust, over-the-air grouping; none offers a
typed phrase), and its only delta over SoftAP is phone-free, agreement-free spontaneous
pairing. It is deferred because:

- It moves **key establishment over the air**, which conflicts with the authentication-first
  threat model — passive sniff captures key material, active rogue-join reduces admission to
  "in range during a short window" (Bluetooth *Just Works*).
- The commercial units tolerate this because their protocols are **secret** (obscurity backs
  the weak pairing). **This project publishes its protocol**, so that obscurity does not
  exist for us — OTA proximity bind is weaker here than it is for them, and would need real
  authenticated key agreement (ECDH + out-of-band confirmation) to be sound. With **no
  screen**, the out-of-band step (numeric compare / spoken code / LED-blink code) is costly
  and partly defeats the "no communication needed" advantage.
- SoftAP already covers the "no typing" case, so button-bind adds a second binding subsystem
  for only the spontaneous-meetup case.

Revisit if spontaneous phone-free pairing becomes a required use case; if so, build it as an
**explicit low-security convenience path** (short window, all parties deliberately in bind
mode, reduced TX power, distinct LED/audio state, weaker-auth surfaced) — never presented as
equivalent to the pre-shared phrase.

## Failure handling — no silent defaults

Consistent with the project rule — **no fallbacks, no silent default values**: on error, throw/log and surface it rather than papering over it with a default:

- A packet that **fails authentication** (bad tag) is **dropped and accounted for** —
  surfaced as a rejected/unauthenticated counter — not silently ignored. A rising count is
  an injection attempt or a key mismatch, and must be observable.
- A **replayed** sequence number (already-seen in the sender's current session) is dropped by
  the existing dedup path and likewise counted. **Honest limit:** the window is per
  (originator, session), and a sender's session changes on every reboot — so replay protection
  holds *within* a session but a sustained replay of `OMI_DEDUP_SESSION_SWITCH`+ consecutive
  frames from a captured session can force a window reset. Documented, not solved (below).
- A node that **cannot derive the key** (missing/invalid phrase) errors and signals its
  state — it does not join unauthenticated or assume a default key.

## Decided in the host implementation (`core/src/crypto.c`)

- **KDF:** PBKDF2-HMAC-SHA256, 10000 iterations, deterministic per-phrase salt. Iteration
  count is provisional — re-measure against the ESP32 join-time budget on hardware.
- **AEAD:** AES-128-CCM with an 8-byte truncated tag. (CCM over CTR+MAC — avoids GHASH, which
  is unaccelerated on the original ESP32.)
- **API:** PSA Crypto (portable across host mbedTLS 4.x and ESP-IDF's mbedTLS).

## Open items (finalize with platform)

- KDF iteration count vs. measured ESP32 join-time (10000 is a placeholder).
- Key-rotation trigger and mechanism (nonce-rollover guard; optional periodic rekey).
- **Cross-session replay.** The per-boot `session` makes a reboot recoverable and keeps nonces
  unique, but a receiver has no way to tell a genuine new session from a replayed old one
  beyond the consecutive-frame gate (see Nonce, above). A monotonic boot counter in NVS (a
  session that must strictly increase) or a join handshake would close it; both are unbuilt.
- Beacon/slot-map authentication (the control plane, not just voice payloads).
- Provisioning AP credential — procedural mitigation accepted now (see Provisioning §3); a
  per-device AP password is deferred, revisit if a cleaner surfacing mechanism appears.
