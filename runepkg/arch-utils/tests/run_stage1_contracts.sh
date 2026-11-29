#!/bin/sh
# ******************************************************************************
# - Filename:    run_stage1_contracts.sh
# - Author:      <michkochris@gmail.com>
# - Date:        2026-11-28
# - Description: Deterministic PATH=/nonexistent contract test suite for Stage 1 arch-utils / nullmatter applets
# - LICENSE:     GPLv3
# ******************************************************************************/
set -eu

BIN="${1:-./arch-utils}"
WORK="/tmp/runepkg_contract_$$"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/stage"
printf "hello-runepkg\n" > "$WORK/stage/app"

echo "==> Running stripped-PATH (PATH=/nonexistent) contract checks against $BIN"

# 1. mkdir -p
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" mkdir -p "$WORK/usr/bin" "$WORK/bin"

# 2. cp -a
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" cp -a "$WORK/stage/app" "$WORK/usr/bin/app"

# 3. ln -s (valid in-sysroot relative link)
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" ln -s ../usr/bin/app "$WORK/bin/app"

# 4. readlink & readlink -f
RAW_LINK=$(LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" readlink "$WORK/bin/app")
CANON_LINK=$(LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" readlink -f "$WORK/bin/app")
[ "$RAW_LINK" = "../usr/bin/app" ]
[ "$CANON_LINK" = "$WORK/usr/bin/app" ]

# 5. chmod & touch -t
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" chmod 755 "$WORK/usr/bin/app"
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" touch -t 202608260000 "$WORK/usr/bin/app"
MODE=$(stat -c '%a' "$WORK/usr/bin/app")
[ "$MODE" = "755" ]

# 6. Jail escape refusal via ln -s
if LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" ln -s ../../../etc/passwd "$WORK/bin/escape" 2>/dev/null; then
    echo "[FAIL] jail escape symlink was not blocked!"
    exit 1
fi

# 7. Non-symlink-following rm -rf safety
LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent "$BIN" --sysroot="$WORK" rm -rf "$WORK/bin/app"
[ ! -L "$WORK/bin/app" ]
[ -f "$WORK/usr/bin/app" ]

echo "[PASS] All PATH=/nonexistent Stage 1 contract checks succeeded."
