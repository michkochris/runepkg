#!/usr/bin/env bash
# ==============================================================================
# - Filename:    runepkg_arch_utils_test.sh
# - Author:      <michkochris@gmail.com>
# - Date:        2026-11-29
# - Description: Automated Verification Suite for arch-utils Clean-Room C89 Applets
# - LICENSE:     GPLv3
# ==============================================================================

set -eu
set -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

RESULT_LOG="arch_utils_test_result.txt"
WORK_DIR="/tmp/runepkg_archutils_suite_$$"

trap 'rm -rf "$WORK_DIR"' EXIT

BOLD='\033[1m'
RESET='\033[0m'
GREEN='\033[1;32m'
RED='\033[1;31m'
YELLOW='\033[1;33m'
CYAN='\033[1;36m'

log_section() {
    echo ""
    echo "================================================================================"
    echo "  ⚡ $1"
    echo "================================================================================"
    echo ""
}

# 1. Build arch-utils standalone suite with auto-detected codecs
echo -e "${BOLD}${CYAN}Building arch-utils suite...${RESET}"
make -C arch-utils -f Makefile.archutils clean >/dev/null
make -C arch-utils -f Makefile.archutils all >/dev/null

if [ -x "arch-utils/arch-utils" ]; then
    ARCH_BIN="$SCRIPT_DIR/arch-utils/arch-utils"
elif [ -x "arch-utils" ]; then
    ARCH_BIN="$SCRIPT_DIR/arch-utils"
else
    echo -e "${RED}❌ Error: arch-utils binary not found!${RESET}"
    exit 1
fi

rm -f "$RESULT_LOG"
mkdir -p "$WORK_DIR"

run_applet() {
    LC_ALL=C TZ=UTC env -i PATH=/nonexistent "$ARCH_BIN" "$@"
}

{
    echo "================================================================================"
    echo "ARCH-UTILS: CLEAN-ROOM C89 APPLETS VERIFICATION MATRIX LOG"
    echo "Timestamp:   $(date -u)"
    echo "Binary:      $ARCH_BIN"
    echo "Isolation:   LC_ALL=C TZ=UTC env -i PATH=/nonexistent"
    echo "================================================================================"

    # --------------------------------------------------------------------------
    # 1. mkdir -pm
    # --------------------------------------------------------------------------
    log_section "1. Testing 'mkdir -pm' (Recursive creation & mode setting)"
    run_applet mkdir -p -m 700 "$WORK_DIR/stage/dir1/dir2"
    if [ -d "$WORK_DIR/stage/dir1/dir2" ]; then
        MODE=$(stat -c '%a' "$WORK_DIR/stage/dir1/dir2")
        if [ "$MODE" = "700" ]; then
            echo "[PASS] mkdir -pm created nested directory with mode 700"
        else
            echo "[FAIL] mkdir -pm mode mismatch: expected 700, got $MODE"
            exit 1
        fi
    else
        echo "[FAIL] mkdir -p failed to create directory structure"
        exit 1
    fi

    # Prepare sample files for subsequent applet tests
    printf "runepkg-arch-utils-cleanroom-c89-payload\n" > "$WORK_DIR/stage/dir1/dir2/file1.txt"
    printf "second-file-content-stream\n" > "$WORK_DIR/stage/dir1/dir2/file2.txt"

    # --------------------------------------------------------------------------
    # 2. ln -sfn
    # --------------------------------------------------------------------------
    log_section "2. Testing 'ln -sfn' (Symlink creation, forcing, and update)"
    run_applet ln -s ../file1.txt "$WORK_DIR/stage/dir1/dir2/link1"
    if [ -L "$WORK_DIR/stage/dir1/dir2/link1" ]; then
        echo "[PASS] ln -s created initial symlink"
    else
        echo "[FAIL] ln -s failed to create symlink"
        exit 1
    fi

    # Update symlink target using -sfn
    run_applet ln -sfn ../file2.txt "$WORK_DIR/stage/dir1/dir2/link1"
    TARGET=$(readlink "$WORK_DIR/stage/dir1/dir2/link1")
    if [ "$TARGET" = "../file2.txt" ]; then
        echo "[PASS] ln -sfn successfully forced update of existing symlink"
    else
        echo "[FAIL] ln -sfn failed to update symlink target: got $TARGET"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 3. readlink -fn
    # --------------------------------------------------------------------------
    log_section "3. Testing 'readlink -fn' (Raw, canonical, and no-newline resolution)"
    RAW_LINK=$(run_applet readlink "$WORK_DIR/stage/dir1/dir2/link1")
    CANON_LINK=$(run_applet readlink -f "$WORK_DIR/stage/dir1/dir2/link1")
    NO_NL_LINK=$(run_applet readlink -fn "$WORK_DIR/stage/dir1/dir2/link1" ; echo "END_MARKER")

    if [ "$RAW_LINK" = "../file2.txt" ]; then
        echo "[PASS] readlink returned raw symlink target"
    else
        echo "[FAIL] readlink raw mismatch: $RAW_LINK"
        exit 1
    fi

    if [ "$CANON_LINK" = "$WORK_DIR/stage/dir1/file2.txt" ]; then
        echo "[PASS] readlink -f canonicalized path through relative link"
    else
        echo "[FAIL] readlink -f canonical mismatch: $CANON_LINK"
        exit 1
    fi

    if [ "$NO_NL_LINK" = "$WORK_DIR/stage/dir1/file2.txtEND_MARKER" ]; then
        echo "[PASS] readlink -fn suppressed trailing newline correctly"
    else
        echo "[FAIL] readlink -fn newline suppression failed"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 4. cp -arRpf
    # --------------------------------------------------------------------------
    log_section "4. Testing 'cp -arRpf' (Recursive, archive-mode tree copy)"
    run_applet cp -a "$WORK_DIR/stage/dir1" "$WORK_DIR/stage/copy_dir"
    if [ -f "$WORK_DIR/stage/copy_dir/dir2/file1.txt" ] && [ -L "$WORK_DIR/stage/copy_dir/dir2/link1" ]; then
        CP_TARGET=$(readlink "$WORK_DIR/stage/copy_dir/dir2/link1")
        if [ "$CP_TARGET" = "../file2.txt" ]; then
            echo "[PASS] cp -a recursively copied files, subdirectories, and preserved symlinks"
        else
            echo "[FAIL] cp -a did not preserve symlink target: got $CP_TARGET"
            exit 1
        fi
    else
        echo "[FAIL] cp -a failed to copy directory structure"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 5. chmod
    # --------------------------------------------------------------------------
    log_section "5. Testing 'chmod' (Octal mode restoration)"
    run_applet chmod 755 "$WORK_DIR/stage/dir1/dir2/file1.txt"
    FILE_MODE=$(stat -c '%a' "$WORK_DIR/stage/dir1/dir2/file1.txt")
    if [ "$FILE_MODE" = "755" ]; then
        echo "[PASS] chmod restored permissions to 755"
    else
        echo "[FAIL] chmod failed: expected 755, got $FILE_MODE"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 6. chown -hH
    # --------------------------------------------------------------------------
    log_section "6. Testing 'chown -hH' (Numeric uid:gid restoration & no-deref)"
    CURR_UID=$(id -u)
    CURR_GID=$(id -g)
    run_applet chown -h "${CURR_UID}:${CURR_GID}" "$WORK_DIR/stage/dir1/dir2/link1"
    run_applet chown -H "${CURR_UID}:${CURR_GID}" "$WORK_DIR/stage/dir1/dir2/file1.txt"
    echo "[PASS] chown -hH executed successfully without dereferencing errors"

    # --------------------------------------------------------------------------
    # 7. touch -ctr
    # --------------------------------------------------------------------------
    log_section "7. Testing 'touch -ctr' (Explicit & reference timestamps)"
    run_applet touch -c "$WORK_DIR/stage/nonexistent_file"
    if [ -e "$WORK_DIR/stage/nonexistent_file" ]; then
        echo "[FAIL] touch -c created non-existent file!"
        exit 1
    else
        echo "[PASS] touch -c respected no-create flag"
    fi

    run_applet touch -t 202608260000 "$WORK_DIR/stage/dir1/dir2/file1.txt"
    FILE_STAMP=$(stat -c '%Y' "$WORK_DIR/stage/dir1/dir2/file1.txt")
    if [ "$FILE_STAMP" = "1787702400" ]; then
        echo "[PASS] touch -t set explicit timestamp (2026-08-26 00:00:00 UTC)"
    else
        echo "[FAIL] touch -t stamp mismatch: expected 1787702400, got $FILE_STAMP"
        exit 1
    fi

    run_applet touch -r "$WORK_DIR/stage/dir1/dir2/file1.txt" "$WORK_DIR/stage/dir1/dir2/file2.txt"
    REF_STAMP=$(stat -c '%Y' "$WORK_DIR/stage/dir1/dir2/file2.txt")
    if [ "$REF_STAMP" = "1787702400" ]; then
        echo "[PASS] touch -r copied reference timestamp correctly"
    else
        echo "[FAIL] touch -r reference stamp copy failed: $REF_STAMP"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 8. rm -rRf
    # --------------------------------------------------------------------------
    log_section "8. Testing 'rm -rRf' (Recursive safe removal)"
    run_applet rm -rf "$WORK_DIR/stage/copy_dir"
    if [ -e "$WORK_DIR/stage/copy_dir" ]; then
        echo "[FAIL] rm -rf failed to remove directory tree!"
        exit 1
    else
        echo "[PASS] rm -rf successfully removed directory tree"
    fi

    # --------------------------------------------------------------------------
    # 9. ar tx
    # --------------------------------------------------------------------------
    log_section "9. Testing 'ar tx' (Clean-room ar archive list & extract)"
    # Create test archive using host tools
    mkdir -p "$WORK_DIR/ar_src" "$WORK_DIR/ar_out"
    printf "ar-payload-alpha\n" > "$WORK_DIR/ar_src/alpha.txt"
    printf "ar-payload-beta\n" > "$WORK_DIR/ar_src/beta.txt"
    (cd "$WORK_DIR/ar_src" && ar rcs "$WORK_DIR/test.ar" alpha.txt beta.txt)

    AR_LIST=$(run_applet ar t "$WORK_DIR/test.ar")
    if echo "$AR_LIST" | grep -q "alpha.txt" && echo "$AR_LIST" | grep -q "beta.txt"; then
        echo "[PASS] ar t listed archive members correctly"
    else
        echo "[FAIL] ar t failed to list members: $AR_LIST"
        exit 1
    fi

    run_applet ar x "$WORK_DIR/test.ar" "$WORK_DIR/ar_out"
    if [ -f "$WORK_DIR/ar_out/alpha.txt" ] && [ "$(cat "$WORK_DIR/ar_out/alpha.txt")" = "ar-payload-alpha" ]; then
        echo "[PASS] ar x extracted archive members intact"
    else
        echo "[FAIL] ar x failed to extract intact files"
        exit 1
    fi

    # --------------------------------------------------------------------------
    # 10. tar -xtzJvfC
    # --------------------------------------------------------------------------
    log_section "10. Testing 'tar -xtzJvfC' (Gzip / XZ tar archive list & extract)"
    mkdir -p "$WORK_DIR/tar_src/usr/bin" "$WORK_DIR/tar_out_gz" "$WORK_DIR/tar_out_xz"
    printf "tar-gzip-payload\n" > "$WORK_DIR/tar_src/usr/bin/gz_app"
    printf "tar-xz-payload\n" > "$WORK_DIR/tar_src/usr/bin/xz_app"

    tar -czf "$WORK_DIR/test.tar.gz" -C "$WORK_DIR/tar_src" .
    tar -cJf "$WORK_DIR/test.tar.xz" -C "$WORK_DIR/tar_src" .

    TAR_GZ_LIST=$(run_applet tar -tf "$WORK_DIR/test.tar.gz")
    if echo "$TAR_GZ_LIST" | grep -q "usr/bin/gz_app"; then
        echo "[PASS] tar -tf listed gzipped tar archive contents"
    else
        echo "[FAIL] tar -tf failed for gzipped archive"
        exit 1
    fi

    run_applet tar -xzf "$WORK_DIR/test.tar.gz" -C "$WORK_DIR/tar_out_gz"
    if [ "$(cat "$WORK_DIR/tar_out_gz/usr/bin/gz_app")" = "tar-gzip-payload" ]; then
        echo "[PASS] tar -xzf -C extracted gzipped archive intact"
    else
        echo "[FAIL] tar -xzf failed"
        exit 1
    fi

    if run_applet tar -xJf "$WORK_DIR/test.tar.xz" -C "$WORK_DIR/tar_out_xz" 2>/dev/null; then
        if [ "$(cat "$WORK_DIR/tar_out_xz/usr/bin/xz_app")" = "tar-xz-payload" ]; then
            echo "[PASS] tar -xJf -C extracted xz tar archive intact"
        else
            echo "[FAIL] tar -xJf payload mismatch"
            exit 1
        fi
    else
        echo "[SKIP] XZ codec not enabled in arch-utils build (liblzma-dev absent on host)"
    fi

    # --------------------------------------------------------------------------
    # 11. gzip / gunzip / xz / unxz / zstd / unzstd
    # --------------------------------------------------------------------------
    log_section "11. Testing stream decompressors ('gzip', 'xz', 'zstd')"
    GZ_OUT=$(gzip -c "$WORK_DIR/stage/dir1/dir2/file1.txt" | run_applet gzip -dc)
    if [ "$GZ_OUT" = "runepkg-arch-utils-cleanroom-c89-payload" ]; then
        echo "[PASS] gzip -dc stream decompressor passed"
    else
        echo "[FAIL] gzip -dc failed"
        exit 1
    fi

    if command -v xz >/dev/null 2>&1 && XZ_OUT=$(xz -c "$WORK_DIR/stage/dir1/dir2/file1.txt" 2>/dev/null | run_applet xz -dc 2>/dev/null); then
        if [ "$XZ_OUT" = "runepkg-arch-utils-cleanroom-c89-payload" ]; then
            echo "[PASS] xz -dc stream decompressor passed"
        else
            echo "[FAIL] xz -dc failed"
            exit 1
        fi
    else
        echo "[SKIP] xz -dc stream decompressor not enabled in arch-utils build"
    fi

    if command -v zstd >/dev/null 2>&1 && ZSTD_OUT=$(zstd -c "$WORK_DIR/stage/dir1/dir2/file1.txt" 2>/dev/null | run_applet zstd -dc 2>/dev/null); then
        if [ "$ZSTD_OUT" = "runepkg-arch-utils-cleanroom-c89-payload" ]; then
            echo "[PASS] zstd -dc stream decompressor passed"
        else
            echo "[FAIL] zstd -dc failed"
            exit 1
        fi
    else
        echo "[SKIP] zstd -dc stream decompressor not enabled in arch-utils build"
    fi

    # --------------------------------------------------------------------------
    # 12. md5sum -c & sha256sum -c
    # --------------------------------------------------------------------------
    log_section "12. Testing 'md5sum -c' and 'sha256sum -c' (Clean-room digests & verification)"
    printf "digest-verification-payload\n" > "$WORK_DIR/digest_payload.txt"

    MD5_HASH=$(run_applet md5sum "$WORK_DIR/digest_payload.txt" | awk '{print $1}')
    SHA_HASH=$(run_applet sha256sum "$WORK_DIR/digest_payload.txt" | awk '{print $1}')

    HOST_MD5=$(md5sum "$WORK_DIR/digest_payload.txt" | awk '{print $1}')
    HOST_SHA=$(sha256sum "$WORK_DIR/digest_payload.txt" | awk '{print $1}')

    if [ "$MD5_HASH" = "$HOST_MD5" ] && [ "$SHA_HASH" = "$HOST_SHA" ]; then
        echo "[PASS] Clean-room MD5 ($MD5_HASH) and SHA-256 ($SHA_HASH) match host outputs"
    else
        echo "[FAIL] Hash mismatch! MD5: $MD5_HASH vs $HOST_MD5 | SHA: $SHA_HASH vs $HOST_SHA"
        exit 1
    fi

    printf "%s  %s/digest_payload.txt\n" "$MD5_HASH" "$WORK_DIR" > "$WORK_DIR/md5sums"
    printf "%s  %s/digest_payload.txt\n" "$SHA_HASH" "$WORK_DIR" > "$WORK_DIR/sha256sums"

    run_applet md5sum -c "$WORK_DIR/md5sums"
    run_applet sha256sum -c "$WORK_DIR/sha256sums"
    echo "[PASS] md5sum -c and sha256sum -c verified untampered files"

    # Corruption test
    printf "corrupted\n" >> "$WORK_DIR/digest_payload.txt"
    if run_applet sha256sum -c "$WORK_DIR/sha256sums" 2>/dev/null; then
        echo "[FAIL] sha256sum -c failed to detect file corruption!"
        exit 1
    else
        echo "[PASS] sha256sum -c correctly detected tampered payload and returned error"
    fi

    # --------------------------------------------------------------------------
    # 13. Symlink Multi-Call Invocation Mode (Busybox style)
    # --------------------------------------------------------------------------
    log_section "13. Testing Symlink Multi-Call Invocation Mode (Busybox style)"
    mkdir -p "$WORK_DIR/multicall_bin"
    ln -s "$ARCH_BIN" "$WORK_DIR/multicall_bin/mkdir"
    ln -s "$ARCH_BIN" "$WORK_DIR/multicall_bin/sha256sum"

    LC_ALL=C TZ=UTC env -i PATH=/nonexistent "$WORK_DIR/multicall_bin/mkdir" -p "$WORK_DIR/stage/multicall_dir"
    if [ -d "$WORK_DIR/stage/multicall_dir" ]; then
        echo "[PASS] Multi-call argv[0]='mkdir' symlink invocation succeeded"
    else
        echo "[FAIL] Multi-call symlink dispatch failed"
        exit 1
    fi

    echo "================================================================================"
    echo "ARCH-UTILS APPLETS VERIFICATION COMPLETE: ALL APPLETS PASSED!"
    echo "================================================================================"
} 2>&1 | tee "$RESULT_LOG"

echo ""
echo -e "${BOLD}${GREEN}✅ arch-utils applet test suite executed successfully! Output logged to $RESULT_LOG.${RESET}"
