#!/usr/bin/env bash
#
# bench-provision.sh — inject a binding phrase into a node's NVS over USB (no captive portal).
#
# The mesh-node firmware reads namespace "omi" / key "phrase" (string) on boot and, if present,
# skips the SoftAP provisioning portal (see mesh-node/main/provisioning.c → NVS_NS / NVS_KEY).
# This writes that key directly so bench boards come up *configured* without a phone. Flashing
# the same phrase onto ≥2 boards makes them derive the same group → they hear each other.
#
# Usage:
#   bench-provision.sh --port /dev/cu.XXXX --phrase "open-mesh-bench-2026" [--flash-app]
#
#   --flash-app   also flash the mesh-node app (bootloader + partition table + app) first;
#                 otherwise only the NVS phrase is written (app assumed already flashed)
#
# There is NO default phrase — provisioning is explicit (mirrors the firmware: an unconfigured
# node serves the portal, it never assumes a phrase). Env: IDF_ENV overrides the ESP-IDF python
# env bin dir holding esptool.py; errors if absent.
#
set -euo pipefail

IDF_ENV="${IDF_ENV:-$HOME/.espressif/python_env/idf5.4_py3.12_env/bin}"
PY="$IDF_ENV/python"
ESPTOOL="$IDF_ENV/esptool.py"
NVSGEN="$HOME/esp/esp-idf/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NODE_DIR="$SCRIPT_DIR/../mesh-node"
PARTS="$NODE_DIR/partitions.csv"

PORT=""; PHRASE=""; FLASH_APP=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --port)      PORT="${2:?--port needs a value}"; shift 2 ;;
    --phrase)    PHRASE="${2:?--phrase needs a value}"; shift 2 ;;
    --flash-app) FLASH_APP=1; shift ;;
    -h|--help)   sed -n '2,20p' "$0"; exit 0 ;;
    *) echo "error: unknown argument: $1" >&2; exit 64 ;;
  esac
done

[[ -n "$PORT"   ]] || { echo "error: --port is required" >&2; exit 64; }
[[ -n "$PHRASE" ]] || { echo "error: --phrase is required (no default phrase — provisioning is explicit)" >&2; exit 64; }
[[ -x "$PY" && -f "$ESPTOOL" ]] || { echo "error: ESP-IDF python env not at $IDF_ENV (set IDF_ENV)" >&2; exit 69; }
[[ -f "$NVSGEN" ]] || { echo "error: nvs_partition_gen.py not found at $NVSGEN" >&2; exit 69; }
[[ -f "$PARTS"  ]] || { echo "error: partitions.csv not found at $PARTS" >&2; exit 69; }

# nvs partition offset/size from partitions.csv — do not hardcode
read -r NVS_OFF NVS_SIZE < <(awk -F',' '/^[[:space:]]*nvs[[:space:]]*,/ {gsub(/ /,"",$4);gsub(/ /,"",$5);print $4,$5;exit}' "$PARTS")
[[ -n "${NVS_OFF:-}" && -n "${NVS_SIZE:-}" ]] || { echo "error: could not read nvs offset/size from $PARTS" >&2; exit 65; }
echo "nvs partition: offset=$NVS_OFF size=$NVS_SIZE (from partitions.csv)"

TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
printf 'key,type,encoding,value\nomi,namespace,,\nphrase,data,string,%s\n' "$PHRASE" > "$TMP/nvs.csv"
"$PY" "$NVSGEN" generate "$TMP/nvs.csv" "$TMP/nvs.bin" "$NVS_SIZE" >/dev/null
echo "generated NVS image: phrase (${#PHRASE} chars) → namespace omi / key phrase"

esptool() { "$PY" "$ESPTOOL" --chip esp32s3 --port "$PORT" -b 460800 "$@"; }

if [[ "$FLASH_APP" -eq 1 ]]; then
  B="$NODE_DIR/build"
  [[ -f "$B/mesh-node.bin" ]] || { echo "error: $B/mesh-node.bin not built — run 'idf.py build' in mesh-node first" >&2; exit 69; }
  echo "flashing app + phrase to $PORT ..."
  esptool --before default_reset --after hard_reset write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0 "$B/bootloader/bootloader.bin" \
    0x8000 "$B/partition_table/partition-table.bin" \
    0x10000 "$B/mesh-node.bin" \
    "$NVS_OFF" "$TMP/nvs.bin"
else
  echo "writing phrase to NVS only on $PORT ..."
  esptool --before default_reset --after hard_reset write_flash "$NVS_OFF" "$TMP/nvs.bin"
fi
echo "done — node boots configured (namespace omi / key phrase). Same phrase on ≥2 boards = same group."
