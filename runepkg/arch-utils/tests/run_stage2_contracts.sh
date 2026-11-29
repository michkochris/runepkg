#!/bin/sh
# ******************************************************************************
# - Filename:    run_stage2_contracts.sh
# - Author:      <michkochris@gmail.com>
# - Date:        2026-11-28
# - Description: Deterministic PATH=/nonexistent contract tests for ar, tar, gzip/gunzip applets
# - LICENSE:     GPLv3
# ******************************************************************************/
set -eu

BIN="${1:-./arch-utils}"
WORK="/tmp/runepkg_s2_contract_$$"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/pkg_src/usr/bin" "$WORK/pkg_src/bin" "$WORK/ar_out" "$WORK/sysroot1" "$WORK/sysroot2"
printf "runepkg-stage2-ok\n" > "$WORK/pkg_src/usr/bin/tool"
chmod 755 "$WORK/pkg_src/usr/bin/tool"
ln -s ../usr/bin/tool "$WORK/pkg_src/bin/tool"

# Build a real gzip-compressed tarball and ar archive using host tools as test fixture
tar -czf "$WORK/data.tar.gz" -C "$WORK/pkg_src" .
printf "2.0\n" > "$WORK/debian-binary"
(cd "$WORK" && ar rcs "$WORK/sample.deb" debian-binary data.tar.gz)

echo "==> Running Stage 2 PATH=/nonexistent contract checks against $BIN"

# 1. ar t
LIST_OUT=$(LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" ar t "$WORK/sample.deb")
printf "%s\n" "$LIST_OUT" | grep -q "^debian-binary$"
printf "%s\n" "$LIST_OUT" | grep -q "^data.tar.gz$"

# 2. ar x
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" ar x "$WORK/sample.deb" "$WORK/ar_out"
[ -f "$WORK/ar_out/debian-binary" ]
[ -f "$WORK/ar_out/data.tar.gz" ]

# 3. tar -xzf directly into sysroot1
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK/sysroot1" tar -xzf "$WORK/ar_out/data.tar.gz" -C "$WORK/sysroot1"
[ -f "$WORK/sysroot1/usr/bin/tool" ]
[ -L "$WORK/sysroot1/bin/tool" ]

# 4. gzip -dc piped into tar -xf - into sysroot2
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" gzip -dc "$WORK/ar_out/data.tar.gz" | \
    LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK/sysroot2" tar -xf - -C "$WORK/sysroot2"
[ -f "$WORK/sysroot2/usr/bin/tool" ]
[ -L "$WORK/sysroot2/bin/tool" ]
[ "$(cat "$WORK/sysroot2/usr/bin/tool")" = "runepkg-stage2-ok" ]

echo "[PASS] All Stage 2 PATH=/nonexistent ar/tar/gzip contract checks succeeded."
