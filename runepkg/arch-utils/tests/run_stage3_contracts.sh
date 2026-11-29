#!/bin/sh
# ******************************************************************************
# - Filename:    run_stage3_contracts.sh
# - Author:      <michkochris@gmail.com>
# - Date:        2026-11-28
# - Description: Deterministic PATH=/nonexistent contract tests for md5sum and sha256sum applets
# - LICENSE:     GPLv3
# ******************************************************************************/
set -eu

BIN="${1:-./arch-utils}"
WORK="/tmp/runepkg_s3_contract_$$"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK"
printf "GPLv3 platinum shield\n" > "$WORK/payload.txt"

echo "==> Running Stage 3 PATH=/nonexistent digest contract checks against $BIN"

HOST_MD5=$(md5sum "$WORK/payload.txt" | awk '{print $1}')
HOST_SHA=$(sha256sum "$WORK/payload.txt" | awk '{print $1}')

ARCH_MD5=$(LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" md5sum "$WORK/payload.txt" | awk '{print $1}')
ARCH_SHA=$(LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" sha256sum "$WORK/payload.txt" | awk '{print $1}')

[ "$HOST_MD5" = "$ARCH_MD5" ]
[ "$HOST_SHA" = "$ARCH_SHA" ]

printf "%s  payload.txt\n" "$ARCH_MD5" > "$WORK/md5sums"
printf "%s  payload.txt\n" "$ARCH_SHA" > "$WORK/sha256sums"

LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" md5sum -c "$WORK/md5sums"
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" sha256sum -c "$WORK/sha256sums"

# Tamper with file and confirm -c catches corruption
printf "tampered\n" >> "$WORK/payload.txt"
if LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" sha256sum -c "$WORK/sha256sums" 2>/dev/null; then
    echo "[FAIL] sha256sum -c did not catch tampered file!"
    exit 1
fi

echo "[PASS] All Stage 3 PATH=/nonexistent md5sum/sha256sum contract checks succeeded."
