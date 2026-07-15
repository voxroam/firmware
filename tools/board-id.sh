#!/usr/bin/env bash
#
# board-id.sh — answer "which board is this, and which firmware build is on it?"
#
# Reads the board's MAC and its esp_app_desc_t (the ESP-IDF app descriptor) straight out of
# flash. It does NOT boot the app, so it works on a crash-looping board, and unlike the boot
# banner it needs no reset and no waiting for the next power cycle.
#
# The two facts that matter on this bench are on one line: the MAC identifies the physical
# board (both kits are wired identically and cannot be told apart by looking — see
# BRINGUP-CHECKLIST.md), and the version is `git describe` of the tree the image was built from
# (a `-dirty` suffix means it was built with uncommitted changes: reproducible only by luck).
#
# !! THE VERSION AND DATE CAN LIE — elf_sha CANNOT. !!
# ESP-IDF computes PROJECT_VER (and the build date/time) at CMake CONFIGURE time and bakes them
# into esp_app_desc.c. An incremental build that does not reconfigure keeps the OLD string, so a
# board can report a clean commit while running modified code — observed 2026-07-15: a classic
# built from a dirty tree reported `1bc2642` with no `-dirty`, and a `-D` flag rebuild kept a
# stale timestamp. Consequences:
#   - elf_sha is the hash of the actual linked image: it always changes when the code changes.
#     Use it to answer "are these two boards running the same binary?".
#   - fw= answers "which commit" only if the build reconfigured. For any image whose provenance
#     matters (a handover unit, a bug report), `idf.py fullclean` first — that forces a
#     reconfigure, so the version is recomputed and a dirty tree is honestly reported.
#
# Usage:
#   board-id.sh [--port /dev/cu.XXXX]
#
#   --port   explicit serial device; required when >1 candidate is present
#
# Env override:
#   IDF_ENV  path to the ESP-IDF python env bin dir holding esptool.py
#            (default: the idf5.4 py3.12 env). No fallback — errors if absent.
#
set -euo pipefail

IDF_ENV="${IDF_ENV:-$HOME/.espressif/python_env/idf5.4_py3.12_env/bin}"
PY="$IDF_ENV/python"
ESPTOOL="$IDF_ENV/esptool.py"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PARTS="$SCRIPT_DIR/../mesh-node/partitions.csv"

PORT=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --port)    PORT="${2:?--port needs a value}"; shift 2 ;;
    -h|--help) sed -n '2,22p' "$0"; exit 0 ;;
    *) echo "error: unknown argument: $1" >&2; exit 64 ;;
  esac
done

[[ -x "$PY" && -f "$ESPTOOL" ]] || { echo "error: ESP-IDF python env not at $IDF_ENV (set IDF_ENV)" >&2; exit 69; }
[[ -f "$PARTS" ]] || { echo "error: partitions.csv not found at $PARTS" >&2; exit 69; }

# App partition offset from partitions.csv — do not hardcode.
APP_OFF="$(awk -F',' '/^[[:space:]]*[a-z_]+[[:space:]]*,[[:space:]]*app[[:space:]]*,/ {gsub(/ /,"",$4); print $4; exit}' "$PARTS")"
[[ -n "${APP_OFF:-}" ]] || { echo "error: could not read the app partition offset from $PARTS" >&2; exit 65; }

# port detection (never hardcode; macOS device names vary per board/reconnect)
if [[ -z "$PORT" ]]; then
  shopt -s nullglob
  c=( /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.usbmodem* /dev/cu.SLAB_USBtoUART* )
  shopt -u nullglob
  case "${#c[@]}" in
    0) echo "error: no USB serial device found." >&2; exit 3 ;;
    1) PORT="${c[0]}" ;;
    *) echo "error: multiple candidate ports — pass --port to pick one:" >&2
       printf '         %s\n' "${c[@]}" >&2
       exit 3 ;;
  esac
fi

esptool() { "$PY" "$ESPTOOL" --chip auto --port "$PORT" "$@"; }

MAC="$(esptool chip_id 2>/dev/null | grep -m1 -Eo 'MAC: [0-9a-fA-F:]{17}' | awk '{print $2}')" || true
[[ -n "$MAC" ]] || { echo "error: could not read the MAC on $PORT (board absent, wrong port, or held in reset)" >&2; exit 1; }

# esp_app_desc_t lives at the start of the app image, right after the 0x20-byte image header.
DESC_OFF=$(( APP_OFF + 0x20 ))
TMP="$(mktemp)"; trap 'rm -f "$TMP"' EXIT
esptool read_flash "$DESC_OFF" 0x100 "$TMP" >/dev/null 2>&1 \
  || { echo "error: could not read the app descriptor at $(printf '0x%x' $DESC_OFF)" >&2; exit 1; }

MAC="$MAC" "$PY" - "$TMP" <<'PYEOF'
import os, struct, sys

# esp_app_desc_t (ESP-IDF): magic(4) secure_version(4) reserv1(8) version(32) project_name(32)
# time(16) date(16) idf_ver(32) elf_sha256(32) ...
with open(sys.argv[1], 'rb') as fh:
    b = fh.read(0x100)

magic, = struct.unpack('<I', b[0:4])
if magic != 0xABCD5432:
    # No fallback: an unexpected magic means this is not an app descriptor. Say so, don't guess.
    print(f"error: app-descriptor magic is 0x{magic:08X}, expected 0xABCD5432 — "
          f"no valid app at this offset (erased flash, or a different partition layout)",
          file=sys.stderr)
    sys.exit(1)

def s(lo, hi):
    return b[lo:hi].split(b'\x00', 1)[0].decode('utf-8', 'replace')

version, project = s(16, 48), s(48, 80)
btime, bdate, idf = s(80, 96), s(96, 112), s(112, 144)
sha = b[144:176].hex()[:16]

print(f"mac={os.environ['MAC']}  fw={version}  project={project}")
print(f"  built   {bdate} {btime}   idf={idf}")
print(f"  elf_sha {sha}…")
if version.endswith('-dirty'):
    print("  NOTE: built from a DIRTY tree — uncommitted changes; not reproducible from git alone.")
PYEOF
