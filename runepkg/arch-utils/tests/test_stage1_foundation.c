/******************************************************************************
- Filename:    test_stage1_foundation.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 unit test suite for Stage 1 runepkg_*matter foundation modules
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_archive_contracts.h"
#include "runepkg_mirrormatter.h"
#include "runepkg_neomatter.h"
#include "runepkg_nullmatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_spinmatter.h"
#include "runepkg_truematter.h"
#include "runepkg_voidmatter.h"

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s (line %d)\n", (msg), __LINE__); \
        g_failures++; \
    } else { \
        printf("[PASS] %s\n", (msg)); \
    } \
} while (0)

static void test_magic_detection(void) {
    unsigned char ar_hdr[8]   = { '!', '<', 'a', 'r', 'c', 'h', '>', '\n' };
    unsigned char gz_hdr[2]   = { 0x1F, 0x8B };
    unsigned char xz_hdr[6]   = { 0xFD, '7', 'z', 'X', 'Z', 0x00 };
    unsigned char zst_hdr[4]  = { 0x28, 0xB5, 0x2F, 0xFD };
    unsigned char elf_hdr[4]  = { 0x7F, 'E', 'L', 'F' };
    unsigned char tar_hdr[512];

    memset(tar_hdr, 0, sizeof(tar_hdr));
    memcpy(tar_hdr + 257, "ustar\0", 6);

    CHECK(runepkg_truematter_detect_magic(ar_hdr, sizeof(ar_hdr)) == RUNEPKG_FMT_AR, "detect ar magic");
    CHECK(runepkg_truematter_detect_magic(gz_hdr, sizeof(gz_hdr)) == RUNEPKG_FMT_GZIP, "detect gzip magic");
    CHECK(runepkg_truematter_detect_magic(xz_hdr, sizeof(xz_hdr)) == RUNEPKG_FMT_XZ, "detect xz magic");
    CHECK(runepkg_truematter_detect_magic(zst_hdr, sizeof(zst_hdr)) == RUNEPKG_FMT_ZSTD, "detect zstd magic");
    CHECK(runepkg_truematter_detect_magic(elf_hdr, sizeof(elf_hdr)) == RUNEPKG_FMT_ELF, "detect ELF magic");
    CHECK(runepkg_truematter_detect_magic(tar_hdr, sizeof(tar_hdr)) == RUNEPKG_FMT_TAR_USTAR, "detect USTAR tar magic");
    tar_hdr[156] = 'x';
    CHECK(runepkg_truematter_detect_magic(tar_hdr, sizeof(tar_hdr)) == RUNEPKG_FMT_TAR_PAX, "detect PAX tar magic");
}

static void test_jail_and_paths(void) {
    char out[PATH_MAX];
    runepkg_matter_status_t st;

    st = runepkg_truematter_assert_jail(
        "/tmp/sysroot",
        "/tmp/sysroot/usr/lib64/ld-linux-x86-64.so.2",
        "../lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
        out, sizeof(out)
    );
    CHECK(st == RUNEPKG_MATTER_OK, "jail allows valid in-sysroot relative symlink ../lib/...");

    st = runepkg_truematter_assert_jail(
        "/tmp/sysroot",
        "/tmp/sysroot/usr/bin/evil",
        "../../../etc/passwd",
        out, sizeof(out)
    );
    CHECK(st == RUNEPKG_MATTER_ERR_BOUNDARY, "jail blocks escaping relative symlink ../../../etc/passwd");

    st = runepkg_truematter_assert_jail(
        "/tmp/sysroot",
        "/tmp/sysroot/usr/bin/evil2",
        "/etc/shadow",
        out, sizeof(out)
    );
    CHECK(st == RUNEPKG_MATTER_ERR_BOUNDARY, "jail blocks escaping absolute symlink /etc/shadow");
}

static void test_rawmatter_bomb_limit(void) {
    unsigned char payload[64];
    unsigned char dst_buf[64];
    runepkg_stream_t mem_s;
    runepkg_raw_mem_ctx_t mem_ctx;
    runepkg_matter_status_t st;

    memset(payload, 'A', sizeof(payload));
    runepkg_rawmatter_init_mem_stream(&mem_s, &mem_ctx, payload, sizeof(payload), 16);
    st = runepkg_rawmatter_read_exact(&mem_s, dst_buf, 32);
    CHECK(st == RUNEPKG_MATTER_ERR_LIMIT, "rawmatter enforces max_bytes extraction bomb limit");
}

static void test_filesystem_and_symloop(void) {
    char base[256];
    char p1[PATH_MAX];
    char p2[PATH_MAX];
    char p3[PATH_MAX];
    char resolved[PATH_MAX];
    runepkg_mkdir_opts_t mk;
    runepkg_ln_opts_t ln_o;
    runepkg_rm_opts_t rm_o;
    runepkg_cp_opts_t cp_o;
    runepkg_chmod_opts_t chm_o;
    runepkg_touch_opts_t tch_o;
    struct stat st_info;
    FILE *fp;
    runepkg_matter_status_t st;
    long ts_sec = 0;

    snprintf(base, sizeof(base), "/tmp/runepkg_s1_test_%ld", (long)getpid());
    memset(&mk, 0, sizeof(mk));
    mk.parents = 1;
    mk.mode = 0755;

    snprintf(p1, sizeof(p1), "%s/real_dir/sub", base);
    CHECK(runepkg_neomatter_mkdir(&mk, p1) == RUNEPKG_MATTER_OK, "neomatter mkdir -p creates nested dir");

    snprintf(p2, sizeof(p2), "%s/real_dir/keep.txt", base);
    fp = fopen(p2, "w");
    CHECK(fp != NULL, "create sentinel keep.txt");
    if (fp) {
        fputs("platinum-shield\n", fp);
        fclose(fp);
    }

    memset(&ln_o, 0, sizeof(ln_o));
    ln_o.symbolic = 1;
    ln_o.sysroot = base;
    snprintf(p3, sizeof(p3), "%s/link_dir", base);
    CHECK(runepkg_mirrormatter_link(&ln_o, "real_dir", p3) == RUNEPKG_MATTER_OK, "mirrormatter creates relative symlink link_dir -> real_dir");

    memset(&rm_o, 0, sizeof(rm_o));
    rm_o.recursive = 1;
    rm_o.force = 1;
    rm_o.sysroot = base;
    CHECK(runepkg_voidmatter_remove(&rm_o, p3) == RUNEPKG_MATTER_OK, "voidmatter removes link_dir");
    CHECK(lstat(p3, &st_info) != 0, "link_dir symlink removed");
    CHECK(stat(p2, &st_info) == 0, "voidmatter non-symlink-following preserved real_dir/keep.txt");

    CHECK(runepkg_voidmatter_remove(&rm_o, base) == RUNEPKG_MATTER_ERR_BOUNDARY, "voidmatter refuses to remove sysroot itself");

    snprintf(p1, sizeof(p1), "%s/loop_a", base);
    snprintf(p3, sizeof(p3), "%s/loop_b", base);
    CHECK(runepkg_mirrormatter_link(&ln_o, "loop_b", p1) == RUNEPKG_MATTER_OK, "create loop_a -> loop_b");
    CHECK(runepkg_mirrormatter_link(&ln_o, "loop_a", p3) == RUNEPKG_MATTER_OK, "create loop_b -> loop_a");
    st = runepkg_truematter_readlink_f(base, p1, resolved, sizeof(resolved));
    CHECK(st == RUNEPKG_MATTER_ERR_SYMLOOP, "truematter readlink -f detects symlink loop cleanly");

    memset(&cp_o, 0, sizeof(cp_o));
    cp_o.atomic = 1;
    cp_o.preserve = 1;
    cp_o.force = 1;
    cp_o.sysroot = base;
    snprintf(p1, sizeof(p1), "%s/copied.txt", base);
    CHECK(runepkg_neomatter_copy_file(&cp_o, p2, p1) == RUNEPKG_MATTER_OK, "neomatter atomic copy_file succeeds");

    memset(&chm_o, 0, sizeof(chm_o));
    chm_o.mode = 0600;
    chm_o.sysroot = base;
    CHECK(runepkg_spinmatter_chmod(&chm_o, p1) == RUNEPKG_MATTER_OK, "spinmatter chmod 0600 succeeds");
    CHECK(stat(p1, &st_info) == 0 && (st_info.st_mode & 0777) == 0600, "stat confirms mode 0600");

    CHECK(runepkg_spinmatter_parse_touch_stamp("202608260000", &ts_sec) == RUNEPKG_MATTER_OK, "spinmatter parses touch -t 202608260000");
    memset(&tch_o, 0, sizeof(tch_o));
    tch_o.use_explicit = 1;
    tch_o.atime_sec = ts_sec;
    tch_o.mtime_sec = ts_sec;
    tch_o.sysroot = base;
    CHECK(runepkg_spinmatter_touch(&tch_o, p1) == RUNEPKG_MATTER_OK, "spinmatter touch -t succeeds");
    CHECK(stat(p1, &st_info) == 0 && (long)st_info.st_mtim.tv_sec == ts_sec, "stat confirms exact UTC mtime");

    rm_o.sysroot = NULL;
    CHECK(runepkg_voidmatter_remove(&rm_o, base) == RUNEPKG_MATTER_OK, "cleanup temp test tree");
}

int main(void) {
    test_magic_detection();
    test_jail_and_paths();
    test_rawmatter_bomb_limit();
    test_filesystem_and_symloop();

    if (g_failures > 0) {
        fprintf(stderr, "\nStage 1 tests FAILED (%d failures)\n", g_failures);
        return 1;
    }
    printf("\nAll Stage 1 foundation C89 unit tests PASSED.\n");
    return 0;
}
