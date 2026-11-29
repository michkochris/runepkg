/******************************************************************************
- Filename:    test_stage3_rescue_ffi.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 unit test suite for Stage 3 (digest, redmatter, protomatter, graymatter)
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

#include "archutils/archive.h"
#include "archutils/digest.h"
#include "archutils/fs.h"
#include "runepkg_graymatter.h"

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s (line %d)\n", (msg), __LINE__); \
        g_failures++; \
    } else { \
        printf("[PASS] %s\n", (msg)); \
    } \
} while (0)

static void test_rfc_digests(void) {
    runepkg_md5_ctx_t mctx;
    runepkg_sha256_ctx_t sctx;
    unsigned char mdig[16];
    unsigned char sdig[32];
    char hex[65];

    /* MD5("") */
    runepkg_md5_init(&mctx);
    runepkg_md5_final(&mctx, mdig);
    runepkg_digest_to_hex(mdig, 16, hex);
    CHECK(strcmp(hex, "d41d8cd98f00b204e9800998ecf8427e") == 0, "MD5 empty vector matches RFC 1321");

    /* MD5("abc") */
    runepkg_md5_init(&mctx);
    runepkg_md5_update(&mctx, (const unsigned char *)"abc", 3);
    runepkg_md5_final(&mctx, mdig);
    runepkg_digest_to_hex(mdig, 16, hex);
    CHECK(strcmp(hex, "900150983cd24fb0d6963f7d28e17f72") == 0, "MD5 'abc' vector matches RFC 1321");

    /* SHA-256("") */
    runepkg_sha256_init(&sctx);
    runepkg_sha256_final(&sctx, sdig);
    runepkg_digest_to_hex(sdig, 32, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "SHA-256 empty vector matches FIPS 180-4");

    /* SHA-256("abc") */
    runepkg_sha256_init(&sctx);
    runepkg_sha256_update(&sctx, (const unsigned char *)"abc", 3);
    runepkg_sha256_final(&sctx, sdig);
    runepkg_digest_to_hex(sdig, 32, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
          "SHA-256 'abc' vector matches FIPS 180-4");
}

static void test_protomatter_redmatter_graymatter(void) {
    char root[256];
    char pbuf[512];
    runepkg_graymatter_ctx_t gctx;
    runepkg_redmatter_report_t rep;
    runepkg_ln_opts_t ln_o;
    runepkg_rm_opts_t rm_o;
    struct stat st_info;
    FILE *fp;

    snprintf(root, sizeof(root), "/tmp/runepkg_s3_root_%ld", (long)getpid());
    memset(&gctx, 0, sizeof(gctx));
    gctx.abi_version = runepkg_graymatter_abi_version();

    CHECK(gctx.abi_version == RUNEPKG_GRAYMATTER_ABI_VERSION, "graymatter ABI version matches");
    CHECK(runepkg_graymatter_bootstrap_rootfs(&gctx, root, "amd64", "x86_64-linux-gnu") == 0,
          "protomatter bootstraps amd64 usrmerge rootfs via graymatter");

    snprintf(pbuf, sizeof(pbuf), "%s/bin", root);
    CHECK(lstat(pbuf, &st_info) == 0 && S_ISLNK(st_info.st_mode), "protomatter created /bin -> usr/bin symlink");
    snprintf(pbuf, sizeof(pbuf), "%s/lib64", root);
    CHECK(lstat(pbuf, &st_info) == 0 && S_ISLNK(st_info.st_mode), "protomatter created /lib64 -> usr/lib64 symlink");

    /* Clean bootstrapped rootfs should report zero broken/looping symlinks */
    CHECK(runepkg_graymatter_repair_sysroot(&gctx, root, 0, &rep) == 0, "redmatter clean audit passes");
    CHECK(rep.broken_symlinks == 0 && rep.looping_symlinks == 0 && rep.dpkg_status_present == 1,
          "redmatter confirms zero broken/looping symlinks and dpkg status present");

    /* Inject a broken symlink + mutual loop + corrupted dpkg status stanza */
    memset(&ln_o, 0, sizeof(ln_o));
    ln_o.symbolic = 1;
    ln_o.sysroot  = root;
    snprintf(pbuf, sizeof(pbuf), "%s/etc/dangling", root);
    (void)runepkg_mirrormatter_link(&ln_o, "nonexistent_target", pbuf);
    snprintf(pbuf, sizeof(pbuf), "%s/etc/la", root);
    (void)runepkg_mirrormatter_link(&ln_o, "lb", pbuf);
    snprintf(pbuf, sizeof(pbuf), "%s/etc/lb", root);
    (void)runepkg_mirrormatter_link(&ln_o, "la", pbuf);

    snprintf(pbuf, sizeof(pbuf), "%s/var/lib/dpkg/status", root);
    fp = fopen(pbuf, "w");
    if (fp) {
        fputs("Package: goodpkg\nStatus: install ok installed\nVersion: 1.0\n\n"
              "CorruptTruncatedLineWithoutStatus\n", fp);
        fclose(fp);
    }

    CHECK(runepkg_graymatter_repair_sysroot(&gctx, root, 1, &rep) == 0, "redmatter repairs corrupt dpkg status");
    CHECK(rep.broken_symlinks == 1 && rep.looping_symlinks == 2 && rep.dpkg_status_repaired == 1,
          "redmatter detected 1 broken link, 2 loop links, and repaired dpkg status");

    memset(&rm_o, 0, sizeof(rm_o));
    rm_o.recursive = 1;
    rm_o.force     = 1;
    CHECK(runepkg_voidmatter_remove(&rm_o, root) == RUNEPKG_MATTER_OK, "cleanup Stage 3 test rootfs");
}

int main(void) {
    test_rfc_digests();
    test_protomatter_redmatter_graymatter();

    if (g_failures > 0) {
        fprintf(stderr, "\nStage 3 tests FAILED (%d failures)\n", g_failures);
        return 1;
    }
    printf("\nAll Stage 3 rescue/FFI/digest C89 unit tests PASSED.\n");
    return 0;
}
