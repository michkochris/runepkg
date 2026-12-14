#!/usr/bin/env bash
# verify_static_audit.sh - Zero-External-Utility C89 Rescue Core & Debian Compatibility Audit Script

set -e
set -o pipefail

BOLD='\033[1m'
RESET='\033[0m'
GREEN='\033[1;32m'
RED='\033[1;31m'
YELLOW='\033[1;33m'
CYAN='\033[1;36m'

REQUIRE_STATIC=0
if [[ "$1" == "--static" ]] || [[ "$STATIC_AUDIT" == "1" ]]; then
    REQUIRE_STATIC=1
fi

echo -e "${BOLD}${CYAN}========================================================================${RESET}"
echo -e "${BOLD}${CYAN}  runepkg: Zero-External-Utility C89 Rescue Core & Debian Audit  ${RESET}"
echo -e "${BOLD}${CYAN}========================================================================${RESET}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -f "$SCRIPT_DIR/runepkg" ]; then
    RUNEPKG_BIN="$SCRIPT_DIR/runepkg"
else
    RUNEPKG_BIN="/usr/bin/runepkg"
fi

AUDIT_HOME="/tmp/runepkg_audit_home"
mkdir -p "$AUDIT_HOME"

TARGET_BINS=("$RUNEPKG_BIN")
if [ -f "$SCRIPT_DIR/runas" ]; then
    TARGET_BINS+=("$SCRIPT_DIR/runas")
fi
if [ -f "$SCRIPT_DIR/arch-utils/arch-utils" ]; then
    TARGET_BINS+=("$SCRIPT_DIR/arch-utils/arch-utils")
elif [ -f "$SCRIPT_DIR/arch-utils" ]; then
    TARGET_BINS+=("$SCRIPT_DIR/arch-utils")
fi

# 1. Binary Header Audit across all built targets
echo -e "\n${BOLD}${YELLOW}[1/4] Inspecting ELF Program Headers & Dependencies across targets...${RESET}"
if command -v readelf >/dev/null 2>&1; then
    for bin in "${TARGET_BINS[@]}"; do
        echo -e "  -> Auditing ELF binary: ${BOLD}$(basename "$bin")${RESET} ($bin)"

        IS_DYNAMIC=0
        if readelf -lW "$bin" 2>/dev/null | grep -i INTERP; then
            echo -e "     ${YELLOW}Note: Dynamic ELF build detected (Interpreter present).${RESET}"
            IS_DYNAMIC=1
        else
            echo -e "     ${GREEN}✅ Fully Static ELF: No INTERP program header found!${RESET}"
        fi

        if readelf -d "$bin" 2>/dev/null | grep NEEDED; then
            echo -e "     ${YELLOW}Note: Shared library dependencies present in build.${RESET}"
            IS_DYNAMIC=1
        else
            echo -e "     ${GREEN}✅ Fully Static ELF: Zero NEEDED shared libraries!${RESET}"
        fi

        if [ "$REQUIRE_STATIC" -eq 1 ] && [ "$IS_DYNAMIC" -eq 1 ]; then
            echo -e "     ${RED}❌ FAIL-HARD: Static audit mode requested (--static), but $bin is dynamically linked!${RESET}"
            exit 1
        fi
    done
else
    echo "  readelf not found; skipping ELF header check."
fi

# 2. Stage Dummy Package Structure
STAGING_DIR="/tmp/runepkg_audit_staging"
OUT_DEB="/tmp/runepkg_audit_pkg.deb"
EXTRACT_DIR="/tmp/runepkg_audit_extract"

rm -rf "$STAGING_DIR" "$OUT_DEB" "$EXTRACT_DIR"
mkdir -p "$STAGING_DIR/control" "$STAGING_DIR/data/usr/bin" "$STAGING_DIR/data/usr/share/doc/testpkg"

cat << 'EOF' > "$STAGING_DIR/control/control"
Package: testpkg
Version: 1.0.0
Architecture: amd64
Maintainer: Runar Linux <runepkg@gmail.com>
Description: Zero-external-utility C89 rescue core audit test package.
EOF

echo "echo 'Hello from zero-external-utility runepkg test binary!'" > "$STAGING_DIR/data/usr/bin/test_bin"
chmod 755 "$STAGING_DIR/data/usr/bin/test_bin"
echo "Documentation line 1" > "$STAGING_DIR/data/usr/share/doc/testpkg/copyright"

# 3. Test In-Process Package Building (-b) under PATH=/nonexistent
echo -e "\n${BOLD}${YELLOW}[2/4] Testing Native In-Process .deb Building (-b) under PATH=/nonexistent...${RESET}"
LC_ALL=C TZ=UTC env -i HOME="$AUDIT_HOME" PATH=/nonexistent "$RUNEPKG_BIN" -b "$STAGING_DIR" "$OUT_DEB"

if [ -f "$OUT_DEB" ]; then
    echo -e "  ${GREEN}✅ Native .deb build successful: $OUT_DEB ($(wc -c < "$OUT_DEB") bytes)${RESET}"
else
    echo -e "  ${RED}❌ Native .deb build failed!${RESET}"
    exit 1
fi

# 4. Verify Debian Tooling Compatibility (dpkg-deb)
echo -e "\n${BOLD}${YELLOW}[3/4] Validating Generated .deb with Native dpkg-deb Tooling...${RESET}"
if command -v dpkg-deb >/dev/null 2>&1; then
    echo "  -> Output of 'dpkg-deb -I $OUT_DEB':"
    dpkg-deb -I "$OUT_DEB"
    echo -e "  ${GREEN}✅ dpkg-deb -I passed!${RESET}"

    echo "  -> Output of 'dpkg-deb -c $OUT_DEB':"
    dpkg-deb -c "$OUT_DEB"
    echo -e "  ${GREEN}✅ dpkg-deb -c passed!${RESET}"
else
    echo "  dpkg-deb not found on host; skipping native dpkg-deb validation."
fi

# 5. Test In-Process Extraction (-u) & Checksum Round-Trip under PATH=/nonexistent
echo -e "\n${BOLD}${YELLOW}[4/4] Testing Native In-Process Unpack (-u) & Checksum Round-Trip under PATH=/nonexistent...${RESET}"
LC_ALL=C TZ=UTC env -i HOME="$AUDIT_HOME" PATH=/nonexistent "$RUNEPKG_BIN" -u "$OUT_DEB" "$EXTRACT_DIR"

UNPACKED_BIN="$EXTRACT_DIR/data/usr/bin/test_bin"
if [ -f "$UNPACKED_BIN" ]; then
    ORIG_HASH=$(sha256sum "$STAGING_DIR/data/usr/bin/test_bin" | awk '{print $1}')
    UNPACK_HASH=$(sha256sum "$UNPACKED_BIN" | awk '{print $1}')
    if [ "$ORIG_HASH" = "$UNPACK_HASH" ]; then
        echo -e "  ${GREEN}✅ Unpacked payload SHA-256 matches original source: $UNPACK_HASH${RESET}"
    else
        echo -e "  ${RED}❌ SHA-256 mismatch! Original: $ORIG_HASH vs Unpacked: $UNPACK_HASH${RESET}"
        exit 1
    fi
else
    echo -e "  ${RED}❌ Unpacked payload file missing at $UNPACKED_BIN${RESET}"
    exit 1
fi

# 6. Kernel Syscall Audit (strace execve count)
if command -v strace >/dev/null 2>&1; then
    echo -e "\n${BOLD}${YELLOW}[5/5] Kernel-level Syscall Audit (strace execve count)...${RESET}"
    for cmd_args in "-b $STAGING_DIR $OUT_DEB" "-u $OUT_DEB $EXTRACT_DIR" "sha256sum $OUT_DEB" "ar t $OUT_DEB"; do
        COUNT=$(strace -f -e trace=execve env -i HOME="$AUDIT_HOME" PATH=/nonexistent "$RUNEPKG_BIN" $cmd_args 2>&1 >/dev/null | grep -c '^execve(' || true)
        if [ "$COUNT" -le 2 ]; then
            echo -e "  ${GREEN}✅ Kernel execve count for 'runepkg $cmd_args': $COUNT (Expected <=2: env + runepkg, 0 child processes)${RESET}"
        else
            echo -e "  ${RED}❌ Unexpected child execve calls found! Count: $COUNT${RESET}"
            exit 1
        fi
    done
fi

# Clean up temporary test files
rm -rf "$STAGING_DIR" "$OUT_DEB" "$EXTRACT_DIR" "$AUDIT_HOME"

echo -e "\n${BOLD}${GREEN}========================================================================${RESET}"
echo -e "${BOLD}${GREEN}  ✅ AUDIT COMPLETE: Zero-External-Utility C89 Rescue Core Verified!    ${RESET}"
echo -e "${BOLD}${GREEN}========================================================================${RESET}"
