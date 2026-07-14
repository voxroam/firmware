# voicelink-demo — hear the two-node link by recording it on the laptop

> **Superseded by `../../mesh-node`**, which now carries real Opus voice over the real mesh on
> hardware. Retained as a minimal ESP-NOW + I2S reference.

Proves the intercom voice path end-to-end **without a speaker**: board A (in another room, on a
powerbank) captures its mic and broadcasts it over ESP-NOW; board B (on the laptop) receives it
and streams the audio out USB-serial, where `tools/record-wav.py` captures it to a WAV you play
back. You literally hear your own voice from the other room.

**Demo scope only** — 8 kHz **G.711 µ-law** (telephone quality), no FEC/packet-loss
concealment, no crypto, in-room range. This is *not* the product path (that is Opus + TDMA +
self-heal); it's the shortest route to hearing voice cross the room. µ-law at 8 kHz is 8 KB/s,
which fits the default 115200 console (16-bit PCM would not).

Both boards run the same firmware (TX mic + RX→UART). A transmits; B is recorded.

## 1. Flash both boards

```bash
cd tools/voicelink-demo
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/cu.PORT_A flash
idf.py -p /dev/cu.PORT_B flash
```
Wire an INMP441 to **each** board (VDD→3V3, GND→GND, L/R→GND, SCK→42, WS→41, SD→21).

> Both bench FTDI adapters share the serial `A5069RR4`, so only **one board enumerates at a
> time**: flash board A, unplug it, then plug in and flash board B.

## 2. Two-room test

- **Board A** (far end): plug into a **powerbank**, carry to the other room. It powers up and
  transmits its mic automatically — no laptop needed. Power-cycling it just auto-resumes (~1.5 s;
  connectionless broadcast, nothing to re-pair).
- **Board B** (recorder): keep on the **laptop USB**.

```bash
cd tools
python3 record-wav.py /dev/cu.PORT_B 20 remote-room.wav   # talk into board A during the 20 s
afplay remote-room.wav                                    # macOS; or any player
```

MP3/AAC instead? `ffmpeg -i remote-room.wav remote-room.mp3` (needs ffmpeg).

## Notes / expected imperfections

- The receiver streams raw µ-law bytes over the 115200 console (binary-clean: CR insertion is
  disabled and logs are silenced after a one-time `OMIVOICE-ULAW-8000` marker). `record-wav.py`
  reads it, decodes µ-law → 16-bit, writes an 8 kHz mono WAV. No `audioop` dependency (removed
  in Python 3.13).
- Unacked ESP-NOW broadcast: **packet loss = audible clicks/gaps**. Normal for this demo; the
  product solves it with FEC + concealment + a jitter buffer.
- Both boards transmit continuously and share airtime. For the cleanest recording keep only
  board A near a sound source.
- INMP441 is low-sensitivity — talk within ~10–20 cm. `OMI_MIC_GAIN` in `main/app_main.c` trades
  loudness vs clipping (same knob as the mic-check / `audio_i2s.c`).
- Verified 2026-07-12: self-test recorded real audio A→B; a board-A power-cycle recovered on B
  in ~1.5 s with no intervention.
