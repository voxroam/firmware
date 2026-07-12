#!/usr/bin/env bash
#
# incoming-inspect.sh — incoming hardware inspection for ESP32 / ESP32-S3 boards.
#
# Non-destructive by default: reads chip identity, flash geometry, eFuses, and a
# 64 KB flash read-back. It does NOT flash your firmware. Use it as the first
# bench step on every board before flashing, and record the result per node.
#
# What it canNOT verify (needs a firmware smoke test, separate step):
#   - external PSRAM presence/size (not in eFuse on WROOM/WROVER external-PSRAM parts)
#   - 2.4 GHz radio (ESP-NOW / BLE / BT-Classic) actually transmits/receives
# Those are the parts that matter most for this project, so treat a PASS here as
# "the board is alive and honestly labelled", not "the board is good for the mesh".
#
# Usage:
#   incoming-inspect.sh [--port /dev/cu.XXXX] [--expect s3|classic]
#                       [--label NAME] [--flash-rw-test]
#
#   --port          explicit serial device; required when >1 candidate is present
#   --expect        assert the connected chip family; mismatch => FAIL
#                     s3      -> ESP32-S3 (mesh node)
#                     classic -> ESP32    (Bluetooth-Classic / A2DP consumer link)
#   --label         human label written to the log (e.g. "node-3", "consumer-a")
#   --flash-rw-test DESTRUCTIVE opt-in: erase+write+verify a 4 KB scratch sector at
#                   0x100000. Overwrites any factory demo there. Skip if you want to
#                   keep pre-shipped contents.
#
# Env override:
#   IDF_ENV   path to the ESP-IDF python env bin dir holding esptool.py/espefuse.py
#             (default: the idf5.4 py3.12 env). No fallback — errors if absent.
#
set -euo pipefail

# --- tool location (no fallback: fail loudly if the IDF env is not where we expect)
IDF_ENV="${IDF_ENV:-$HOME/.espressif/python_env/idf5.4_py3.12_env/bin}"
PY="$IDF_ENV/python"
ESPTOOL="$IDF_ENV/esptool.py"
ESPEFUSE="$IDF_ENV/espefuse.py"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LOG_DIR="$SCRIPT_DIR/inspection-logs"
CSV="$SCRIPT_DIR/inspection-log.csv"

# --- args
PORT=""
EXPECT=""
LABEL=""
FLASH_RW_TEST=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --port)          PORT="${2:?--port needs a value}"; shift 2 ;;
    --expect)        EXPECT="${2:?--expect needs s3|classic}"; shift 2 ;;
    --label)         LABEL="${2:?--label needs a value}"; shift 2 ;;
    --flash-rw-test) FLASH_RW_TEST=1; shift ;;
    -h|--help)       sed -n '2,40p' "$0"; exit 0 ;;
    *) echo "error: unknown argument: $1" >&2; exit 64 ;;
  esac
done

# --- output helpers (colour only on a tty)
if [[ -t 1 ]]; then B=$(tput bold); R=$(tput setaf 1); G=$(tput setaf 2); Y=$(tput setaf 3); Z=$(tput sgr0); else B=""; R=""; G=""; Y=""; Z=""; fi
say()  { printf '%s\n' "$*"; }
pass() { printf '  %sPASS%s  %s\n' "$G" "$Z" "$*"; }
fail() { printf '  %sFAIL%s  %s\n' "$R" "$Z" "$*"; ISSUES+=("$*"); }
note() { printf '  %s----%s  %s\n' "$Y" "$Z" "$*"; }
hdr()  { printf '\n%s== %s ==%s\n' "$B" "$*" "$Z"; }

ISSUES=()

# --- preconditions
[[ -x "$PY" ]]        || { echo "error: python not found at $PY — set IDF_ENV or source ~/esp/esp-idf/export.sh" >&2; exit 69; }
[[ -f "$ESPTOOL" ]]   || { echo "error: esptool.py not found at $ESPTOOL" >&2; exit 69; }
[[ -f "$ESPEFUSE" ]]  || { echo "error: espefuse.py not found at $ESPEFUSE" >&2; exit 69; }
mkdir -p "$LOG_DIR"

esptool()  { "$PY" "$ESPTOOL"  "$@"; }
espefuse() { "$PY" "$ESPEFUSE" "$@"; }

# --- port detection (never hardcode; macOS device names vary per board/reconnect)
detect_port() {
  shopt -s nullglob
  # only real USB-UART / native-USB devices; excludes cu.Bluetooth-Incoming-Port, cu.debug-console
  local c=( /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.usbmodem* /dev/cu.SLAB_USBtoUART* )
  shopt -u nullglob
  case "${#c[@]}" in
    0) echo "error: no USB serial device found. Plug the board in; check the cable is a DATA cable, not charge-only." >&2
       echo "       (macOS internal cu.Bluetooth-Incoming-Port / cu.debug-console are ignored.)" >&2
       exit 3 ;;
    1) PORT="${c[0]}" ;;
    *) echo "error: multiple candidate ports — pass --port to pick one:" >&2
       printf '         %s\n' "${c[@]}" >&2
       exit 3 ;;
  esac
}
[[ -n "$PORT" ]] || detect_port
[[ -e "$PORT" ]] || { echo "error: port does not exist: $PORT" >&2; exit 3; }

TS="$(date +%Y%m%dT%H%M%S)"
RAW="$LOG_DIR/session-$TS.log"   # renamed to include MAC once known
say "${B}incoming-inspect${Z}  port=$PORT  ${LABEL:+label=$LABEL  }$([[ -n $EXPECT ]] && echo expect=$EXPECT)"
say "raw log: $RAW"

# ============================================================================
hdr "1. chip identity"
# ============================================================================
# --chip auto lets one command handle ESP32 and ESP32-S3. --before default_reset
# drives the auto-reset lines; if that fails we print the manual download-mode hint.
if ! esptool --chip auto --port "$PORT" chip_id 2>&1 | tee "$RAW" >/dev/null; then
  fail "esptool could not connect."
  note "If this is a native-USB-only S3: hold BOOT, tap RST, release BOOT, retry."
  note "Otherwise: wrong port, bad data cable, or the board is not powering up."
  # still flush what we have and stop — nothing downstream will work
  cat "$RAW"
  printf '\n%sVERDICT: %sFAIL%s (no communication)\n' "$B" "$R" "$Z"
  exit 1
fi
cat "$RAW"

CHIP="$(grep -m1 -Eo 'Chip is [A-Za-z0-9-]+' "$RAW" | sed 's/Chip is //')"
REV="$(grep -m1 -Eo 'revision v[0-9.]+' "$RAW" | sed 's/revision //')"
MAC="$(grep -m1 -Eo 'MAC: ([0-9a-fA-F:]{17})' "$RAW" | awk '{print $2}')"
[[ -n "$CHIP" ]] && pass "chip detected: $CHIP ${REV:+($REV)}" || fail "could not parse chip type"
[[ -n "$MAC"  ]] && pass "base MAC: $MAC" || fail "could not read MAC"

# family expectation
CHIP_FAMILY=""
case "$CHIP" in
  ESP32-S3) CHIP_FAMILY="s3" ;;
  ESP32)    CHIP_FAMILY="classic" ;;
esac
if [[ -n "$EXPECT" ]]; then
  if [[ "$EXPECT" == "$CHIP_FAMILY" ]]; then
    pass "chip family matches --expect $EXPECT"
  else
    fail "chip family mismatch: expected '$EXPECT' but board is '$CHIP' (family '$CHIP_FAMILY')"
  fi
fi
# role reminder (honest about the BT split)
case "$CHIP_FAMILY" in
  s3)      note "role: mesh node. S3 has BLE only — NO Bluetooth-Classic/A2DP." ;;
  classic) note "role: consumer A2DP sink. ESP32-classic has Bluetooth-Classic (A2DP)." ;;
  *)       note "unrecognised chip family for this project." ;;
esac

# ============================================================================
hdr "2. flash geometry"
# ============================================================================
esptool --chip auto --port "$PORT" flash_id 2>&1 | tee -a "$RAW" | sed 's/^/  /'
FLASH_SIZE="$(grep -m1 -Eo 'Detected flash size: [0-9]+MB' "$RAW" | grep -Eo '[0-9]+MB')"
FLASH_MFR="$(grep -m1 -E 'Manufacturer:' "$RAW" | awk '{print $2}')"
if [[ -n "$FLASH_SIZE" ]]; then
  pass "flash size: $FLASH_SIZE (verify this matches what you paid for)"
else
  fail "could not detect flash size"
fi

# ============================================================================
hdr "3. eFuse summary (revision, MAC, security state)"
# ============================================================================
# Fresh boards MUST have secure-boot and flash-encryption DISABLED. If either is
# burned, the board was previously provisioned/tampered — do not trust it blank.
EF="$LOG_DIR/efuse-$TS.txt"
if espefuse --port "$PORT" summary >"$EF" 2>&1; then
  cat "$EF" >>"$RAW"
  # Parse the VALUE token (after the last ' = ', before ' R/W'), NOT the description text.
  # espefuse field descriptions literally contain "enable"/"encryption", so a naive grep for
  # those words false-positives on a virgin part. Field names differ by chip, so try both.
  efuse_val() { grep -E "^$1 " "$EF" | sed -E 's/.* = ([^ ]+) R\/W.*/\1/' | head -1; }
  is_disabled() { case "$1" in False|Disable|0|0b0|0b000|0x0) return 0 ;; *) return 1 ;; esac; }

  # flash encryption: SPI_BOOT_CRYPT_CNT (S3/S2/C-series) or FLASH_CRYPT_CNT (ESP32 classic)
  fe_field=SPI_BOOT_CRYPT_CNT; fe_val="$(efuse_val "$fe_field")"
  [[ -z "$fe_val" ]] && { fe_field=FLASH_CRYPT_CNT; fe_val="$(efuse_val "$fe_field")"; }
  if [[ -z "$fe_val" ]]; then
    fail "could not parse flash-encryption eFuse (dump: $EF)"
  elif is_disabled "$fe_val"; then
    pass "flash encryption: not enabled ($fe_field=$fe_val)"
  else
    fail "FLASH ENCRYPTION is enabled ($fe_field=$fe_val) — not a virgin part"
  fi

  # secure boot: SECURE_BOOT_EN (S3/S2/C-series) or ABS_DONE_0 (ESP32 classic, secure boot v1)
  sb_field=SECURE_BOOT_EN; sb_val="$(efuse_val "$sb_field")"
  [[ -z "$sb_val" ]] && { sb_field=ABS_DONE_0; sb_val="$(efuse_val "$sb_field")"; }
  if [[ -z "$sb_val" ]]; then
    fail "could not parse secure-boot eFuse (dump: $EF)"
  elif is_disabled "$sb_val"; then
    pass "secure boot: not burned ($sb_field=$sb_val)"
  else
    fail "SECURE BOOT is burned ($sb_field=$sb_val) — not a virgin part"
  fi
  # in-package PSRAM shows up in eFuse on some S3 variants; external PSRAM does not
  if PS="$(grep -iE 'PSRAM_(CAP|VENDOR)' "$EF" | head -2)"; then
    [[ -n "$PS" ]] && note "in-package PSRAM eFuse fields present (external PSRAM still needs firmware test)"
  fi
  note "full eFuse dump: $EF"
else
  fail "espefuse summary failed (see $EF)"
fi

# ============================================================================
hdr "4. flash read-back (non-destructive integrity)"
# ============================================================================
DUMP="$LOG_DIR/bootregion-$TS.bin"
if esptool --chip auto --port "$PORT" read_flash 0x0 0x10000 "$DUMP" 2>&1 | tee -a "$RAW" | sed 's/^/  /'; then
  SZ=$(stat -f%z "$DUMP" 2>/dev/null || echo 0)
  if [[ "$SZ" -eq 65536 ]]; then
    pass "read 64 KB from 0x0 (flash bus + read path OK)"
  else
    fail "short read: got $SZ bytes, expected 65536"
  fi
  rm -f "$DUMP"
else
  fail "flash read failed"
fi

# ============================================================================
if [[ "$FLASH_RW_TEST" -eq 1 ]]; then
hdr "5. flash write/verify (DESTRUCTIVE opt-in — scratch sector @0x100000)"
# ============================================================================
  PAT="$LOG_DIR/pat-$TS.bin"; OUT="$LOG_DIR/patrd-$TS.bin"
  # 4 KB deterministic pattern
  "$PY" -c "import sys;sys.stdout.buffer.write(bytes((i*37+13)&0xff for i in range(4096)))" >"$PAT"
  if esptool --chip auto --port "$PORT" write_flash 0x100000 "$PAT" >>"$RAW" 2>&1 \
     && esptool --chip auto --port "$PORT" read_flash 0x100000 0x1000 "$OUT" >>"$RAW" 2>&1; then
    if cmp -s "$PAT" "$OUT"; then
      pass "write→read→verify at 0x100000 (flash cells writable)"
    else
      fail "flash verify mismatch at 0x100000 (suspect flash chip)"
    fi
  else
    fail "flash write/read cycle failed"
  fi
  rm -f "$PAT" "$OUT"
fi

# ============================================================================
hdr "not covered here (do these with the firmware smoke test)"
# ============================================================================
case "$CHIP_FAMILY" in
  s3)      note "TODO firmware: PSRAM alloc test + ESP-NOW/2.4GHz scan (mesh radio)" ;;
  classic) note "TODO firmware: A2DP sink bring-up + BT-Classic inquiry (consumer link)" ;;
esac

# --- rename raw log to include MAC, append CSV row
if [[ -n "$MAC" ]]; then
  MACSAFE="${MAC//:/}"
  FINAL="$LOG_DIR/${MACSAFE}-$TS.log"
  mv "$RAW" "$FINAL"; RAW="$FINAL"
fi
[[ -f "$CSV" ]] || echo "timestamp,label,chip,revision,mac,flash_mfr,flash_size,verdict,issues" >"$CSV"

# ============================================================================
hdr "verdict"
# ============================================================================
if [[ "${#ISSUES[@]}" -eq 0 ]]; then
  VERDICT="PASS"
  printf '  %s%sPASS%s — alive and honestly labelled. Radio/PSRAM still unverified.\n' "$B" "$G" "$Z"
else
  VERDICT="FAIL"
  printf '  %s%sFAIL%s — %d issue(s):\n' "$B" "$R" "$Z" "${#ISSUES[@]}"
  printf '    - %s\n' "${ISSUES[@]}"
fi
ISSUE_STR="$(IFS='; '; echo "${ISSUES[*]:-}")"
echo "$TS,${LABEL:-},${CHIP:-?},${REV:-?},${MAC:-?},${FLASH_MFR:-?},${FLASH_SIZE:-?},$VERDICT,\"$ISSUE_STR\"" >>"$CSV"
say ""
say "logged: $RAW"
say "        $CSV"
[[ "$VERDICT" == "PASS" ]]
