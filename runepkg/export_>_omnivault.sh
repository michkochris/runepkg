#!/usr/bin/env bash
# ==============================================================================
# OMNIVAULT -> RUNEPKG DIRECTIONAL EXPORT SCRIPT
# Exports clean C89 core engine & arch-utils matter modules to Omnivault
# ==============================================================================

set -e

# --- COLOR DEFINITIONS ---
C_RESET="\033[0m"
C_BOLD="\033[1m"
C_GREEN="\033[1;32m"
C_CYAN="\033[1;36m"
C_YELLOW="\033[1;33m"
C_RED="\033[1;31m"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="${OMNIVAULT_DIR:-"$SCRIPT_DIR/../../omnivault/omnivault"}"

printf "${C_CYAN}${C_BOLD}==> [RunePKG Export Engine] Exporting C89 Core Sources to Omnivault...${C_RESET}\n"
printf "    Source: %s\n" "$SCRIPT_DIR"
printf "    Target: %s\n" "$TARGET_DIR"

if [ ! -d "$TARGET_DIR" ]; then
    printf "${C_RED}[ERROR] Target directory '%s' does not exist! Aborting.${C_RESET}\n" "$TARGET_DIR" >&2
    exit 1
fi

# Check Git dirty-tree safety on target repository
if command -v git >/dev/null 2>&1 && [ -d "$TARGET_DIR/../.git" ]; then
    if [ -n "$(git -C "$TARGET_DIR" status --porcelain 2>/dev/null)" ] && [ "$1" != "--force" ]; then
        printf "${C_YELLOW}[WARNING] Target repository '%s' has uncommitted changes.${C_RESET}\n" "$TARGET_DIR"
        printf "          Pass --force to overwrite uncommitted files.\n"
    fi
fi

# Export all runepkg_*.c and runepkg_*.h files
copied_count=0
for src in "$SCRIPT_DIR"/runepkg_*.c "$SCRIPT_DIR"/runepkg_*.h; do
    if [ -f "$src" ]; then
        filename="$(basename "$src")"
        cp -f "$src" "$TARGET_DIR/$filename"
        copied_count=$((copied_count + 1))
    fi
done

printf "${C_GREEN}${C_BOLD}==> Export Successful! Copied %d C89 modules into '%s'.${C_RESET}\n" "$copied_count" "$TARGET_DIR"
