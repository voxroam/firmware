#!/usr/bin/env python3
# Interactive recorder for the voicelink-demo receiver board — YOU control start/stop.
#   ENTER to start, ENTER again to stop (Ctrl-C also stops). Writes a WAV and reports level.
#
# Usage: listen.py [port] [out.wav]
#   port defaults to the only /dev/cu.usbserial-* present.
#   out defaults to recording-<YYYYmmdd-HHMMSS>.wav (timestamped, never overwrites).
#   e.g.  listen.py                      (auto-detect port, timestamped file)
#         listen.py /dev/cu.usbserial-3 me.wav   (explicit name)
#
# Needs pyserial. Run with the ESP-IDF env python (it has pyserial), e.g.:
#   ~/.espressif/python_env/idf5.4_py3.12_env/bin/python firmware/tools/listen.py
import sys, glob, threading, time, wave, struct, math, serial

args = [a for a in sys.argv[1:]]
port = None
out = None
for a in args:
    if a.startswith("/dev/") or a.startswith("COM"):
        port = a
    else:
        out = a
if port is None:
    cands = sorted(glob.glob("/dev/cu.usbserial-*") + glob.glob("/dev/cu.wchusbserial*"))
    if len(cands) == 1:
        port = cands[0]
    else:
        print("specify the receiver port; candidates:", cands or "(none)", file=sys.stderr)
        sys.exit(2)

RATE = 8000
MARK = b"OMIVOICE-ULAW-8000"

def _u2l(u):
    u = ~u & 0xFF
    sign = u & 0x80; exp = (u >> 4) & 7; man = u & 0x0F
    v = (((man << 3) + 0x84) << exp) - 0x84
    return -v if sign else v
DEC = [struct.pack("<h", _u2l(b)) for b in range(256)]

s = serial.Serial()
s.port = port; s.baudrate = 115200; s.timeout = 0.05
s.dtr = False; s.rts = False
s.open()

# ---- connection check: confirm the transmitter's audio is actually arriving ----
print(f"receiver: {port}")
print("checking link to transmitter (board A)...")
up = False
for _ in range(6):
    t0 = time.time(); nb = 0
    while time.time() - t0 < 1.0:
        nb += len(s.read(4096))
    if nb >= 5000:                      # ~8000 B/s at full rate
        print(f"  link UP — {nb} B/s (~8000 = full rate)")
        up = True
        break
    print(f"  waiting for data... {nb} B/s")
if not up:
    print("  ! weak/no data — is board A powered? antenna on the IPEX? in range?")
    print("    (you can still start; the recording will just be quiet/gappy)")

buf = bytearray()
state = {"rec": False, "stop": False}

def reader():
    while not state["stop"]:
        d = s.read(4096)
        if state["rec"] and d:
            buf.extend(d)

t = threading.Thread(target=reader, daemon=True)
t.start()

try:
    input("Press ENTER to START recording... ")
    buf.clear()
    state["rec"] = True
    t0 = time.time()
    if out is None:
        out = time.strftime("recording-%Y%m%d-%H%M%S.wav", time.localtime(t0))
    input("● REC — press ENTER to STOP. ")
except KeyboardInterrupt:
    pass
finally:
    state["rec"] = False
    state["stop"] = True
    time.sleep(0.1)
    s.close()

raw = bytes(buf)
i = raw.find(MARK)
if i >= 0:                       # board rebooted mid-capture — drop up to the marker
    j = i + len(MARK)
    if raw[j:j+2] == b"\r\n": j += 2
    elif raw[j:j+1] == b"\n": j += 1
    raw = raw[j:]

pcm = b"".join(DEC[b] for b in raw)
with wave.open(out, "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(pcm)

n = len(pcm) // 2
if n:
    s16 = struct.unpack("<%dh" % n, pcm)
    rms = int(math.sqrt(sum(x * x for x in s16) / n))
    pk = max(abs(x) for x in s16)
else:
    rms = pk = 0
print(f"\nwrote {out}: {len(raw)} samples ({len(raw)/RATE:.1f}s of audio)  rms={rms} peak={pk}")
print(f"play: afplay {out}")
