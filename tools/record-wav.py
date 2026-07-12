#!/usr/bin/env python3
# Record the G.711 u-law audio streamed by voicelink-demo (receiver board) into a WAV file.
# The board streams continuously, so we just read N seconds of bytes and decode; no reset,
# no dependency on audioop (removed in Python 3.13).
#
# Usage: record-wav.py <port> <seconds> <out.wav>
#   e.g. record-wav.py /dev/cu.usbserial-A5069RR4 20 remote-room.wav
import sys, time, wave, struct, serial

if len(sys.argv) != 4:
    print("usage: record-wav.py <port> <seconds> <out.wav>", file=sys.stderr)
    sys.exit(64)
port, secs, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
RATE = 8000
MARK = b"OMIVOICE-ULAW-8000"

# G.711 u-law → linear16 lookup table (no audioop needed)
def _ulaw2lin(u):
    u = ~u & 0xFF
    sign = u & 0x80
    exp = (u >> 4) & 0x07
    man = u & 0x0F
    val = (((man << 3) + 0x84) << exp) - 0x84
    return -val if sign else val
DEC = [struct.pack('<h', _ulaw2lin(b)) for b in range(256)]

# open WITHOUT toggling DTR/RTS so we don't reset the board mid-stream
s = serial.Serial()
s.port = port; s.baudrate = 115200; s.timeout = 0.2
s.dtr = False; s.rts = False
s.open()

print(f"recording {secs:.0f}s from {port} — talk into the OTHER board now", file=sys.stderr)
raw = bytearray()
end = time.time() + secs
while time.time() < end:
    raw += s.read(8192)
s.close()

# if the board happened to (re)boot and printed the marker, drop everything up to it;
# otherwise the whole capture is already u-law
i = raw.find(MARK)
if i >= 0:
    j = i + len(MARK)
    if raw[j:j+2] == b"\r\n":
        j += 2
    elif raw[j:j+1] == b"\n":
        j += 1
    raw = raw[j:]

pcm = b"".join(DEC[b] for b in raw)
with wave.open(out, "wb") as w:
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(RATE)
    w.writeframes(pcm)
print(f"wrote {out}: {len(raw)} samples ({len(raw)/RATE:.1f}s @ {RATE} Hz)", file=sys.stderr)
