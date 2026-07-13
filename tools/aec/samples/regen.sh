#!/bin/sh
# Regenerate the AEC echo-simulation sample WAVs (fully synthetic — TTS voices + the
# deterministic echo_sim + a synthesized noise bed; no personal recordings).
#
# Requires: macOS `say` (built-in TTS), cmake + ninja (to build the host demo), python3.
# Run from anywhere: sh firmware/tools/aec/samples/regen.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)      # firmware/tools/aec/samples
HOST="$HERE/../../../host"               # firmware/host
DEMO="$HOST/build/aec_echo_demo"

[ -x "$DEMO" ] || { cmake -S "$HOST" -B "$HOST/build" -G Ninja >/dev/null; cmake --build "$HOST/build" >/dev/null; }

FAR_TXT="Alright everyone, heads up. There's a sharp left-hander coming up in about three hundred meters, so ease off the throttle now. The tarmac on the outside looks a little loose, gravel maybe, so hold a tighter line through the apex. After the corner it opens into a nice straight, we can pick the pace back up there. Let's regroup at the petrol station just past the old bridge, I need to top up the tank. Everybody good back there?"
NEAR_TXT="Copy that, I can see the corner now, easing off. Heads up, there's a car merging from the on-ramp on our right, give it some room. Petrol station past the bridge sounds good, I could use a short break too. My visor keeps fogging up a little in this weather. Let's keep the pace steady through here, the surface feels a bit slick to me."

# TTS sources at the 8 kHz bench rate (the demo upsamples to the 16 kHz AEC rate).
say -v Samantha --data-format=LEI16@8000 --file-format=WAVE -o "$HERE/far_remote_female.wav" "$FAR_TXT"
say -v Daniel   --data-format=LEI16@8000 --file-format=WAVE -o "$HERE/near_local_male.wav"   "$NEAR_TXT"

# silent near, matching the far-end length, for the echo-only render
SIL="$HERE/.silent.wav"
python3 - "$HERE/far_remote_female.wav" "$SIL" <<'PY'
import wave,sys
w=wave.open(sys.argv[1]); n=w.getnframes(); fr=w.getframerate(); w.close()
o=wave.open(sys.argv[2],'w'); o.setnchannels(1); o.setsampwidth(2); o.setframerate(fr)
o.writeframes(b'\x00\x00'*n); o.close()
PY

# echo path: -6 dB coupling, 8 ms delay, 16 ms tail, cheap-speaker coloring, +6 dB voice/noise.
"$DEMO" "$SIL"                    "$HERE/far_remote_female.wav" "$HERE/echo_only.wav"     -6
"$DEMO" "$HERE/near_local_male.wav" "$HERE/far_remote_female.wav" "$HERE/mic_sim.wav"       -6
"$DEMO" "$HERE/near_local_male.wav" "$HERE/far_remote_female.wav" "$HERE/mic_sim_noisy.wav" -6 6 "$HERE/noise_bed.wav"
rm -f "$SIL"
echo "regenerated samples in $HERE"
