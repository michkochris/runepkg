/******************************************************************************
- Filename:    test_stage2_archives.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 unit test suite for Stage 2 archive/stream modules (darkmatter, fluxmatter, oddmatter, submatter, exomatter)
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

#include "runepkg_darkmatter.h"
#include "runepkg_exomatter.h"
#include "runepkg_fluxmatter.h"
#include "runepkg_oddmatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_submatter.h"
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

static void make_tar_header(unsigned char *hdr, const char *name, char typeflag,
                            size_t size, mode_t mode, const char *linkname) {
    unsigned long sum = 0;
    size_t i;

    memset(hdr, 0, 512);
    strncpy((char *)hdr, name, 99);
    sprintf((char *)(hdr + 100), "%07o", (unsigned int)mode);
    sprintf((char *)(hdr + 108), "%07o", 0U);
    sprintf((char *)(hdr + 116), "%07o", 0U);
    sprintf((char *)(hdr + 124), "%011lo", (unsigned long)size);
    sprintf((char *)(hdr + 136), "%011lo", 1787702400UL);
    memset(hdr + 148, ' ', 8);
    hdr[156] = (unsigned char)typeflag;
    if (linkname) {
        strncpy((char *)(hdr + 157), linkname, 99);
    }
    memcpy(hdr + 257, "ustar\0", 6);
    memcpy(hdr + 263, "00", 2);

    for (i = 0; i < 512; i++) {
        sum += (unsigned long)hdr[i];
    }
    sprintf((char *)(hdr + 148), "%06lo", sum);
    hdr[154] = '\0';
    hdr[155] = ' ';
}

static void test_oddmatter_pax_and_gnu(void) {
    runepkg_oddmatter_state_t st;
    runepkg_entry_t ent;
    const char *pax_rec = "21 path=usr/bin/rune\n27 mtime=1787702400.123456\n";
    const char *gnu_long = "usr/share/doc/very_long_runepkg_filename.txt";

    runepkg_oddmatter_init(&st);
    CHECK(runepkg_oddmatter_parse_pax(&st, 0, (const unsigned char *)pax_rec, strlen(pax_rec)) == RUNEPKG_MATTER_OK,
          "oddmatter parses PAX path and fractional mtime");

    memset(&ent, 0, sizeof(ent));
    runepkg_oddmatter_apply_and_reset(&st, &ent);
    CHECK(strcmp(ent.path, "usr/bin/rune") == 0, "oddmatter applies PAX path override");
    CHECK(ent.mtime_sec == 1787702400L && ent.mtime_nsec == 123456000L, "oddmatter applies PAX mtime + nsec");

    CHECK(runepkg_oddmatter_parse_gnu_long(&st, 'L', (const unsigned char *)gnu_long, strlen(gnu_long)) == RUNEPKG_MATTER_OK,
          "oddmatter parses GNU 'L' longname");
    memset(&ent, 0, sizeof(ent));
    runepkg_oddmatter_apply_and_reset(&st, &ent);
    CHECK(strcmp(ent.path, gnu_long) == 0, "oddmatter applies GNU 'L' longname override");
}

static void test_submatter_jail_escape_block(void) {
    unsigned char tar_buf[512 * 4];
    runepkg_stream_t mem_s;
    runepkg_raw_mem_ctx_t mem_ctx;
    runepkg_tar_opts_t topts;
    runepkg_rm_opts_t rm_o;
    char out_dir[256];
    runepkg_matter_status_t st;

    memset(tar_buf, 0, sizeof(tar_buf));
    make_tar_header(tar_buf, "../../escape_evil.txt", '0', 5, (mode_t)0644, NULL);
    memcpy(tar_buf + 512, "pwned", 5);

    snprintf(out_dir, sizeof(out_dir), "/tmp/runepkg_tar_jail_%ld", (long)getpid());
    runepkg_rawmatter_init_mem_stream(&mem_s, &mem_ctx, tar_buf, sizeof(tar_buf), 0);

    memset(&topts, 0, sizeof(topts));
    topts.sysroot = out_dir;
    topts.strip_leading_dot = 1;

    st = runepkg_submatter_extract_to_dir(&mem_s, out_dir, &topts, 0);
    CHECK(st == RUNEPKG_MATTER_ERR_BOUNDARY, "submatter blocks path traversal ../../escape_evil.txt inside tar");

    memset(&rm_o, 0, sizeof(rm_o));
    rm_o.recursive = 1;
    rm_o.force = 1;
    (void)runepkg_voidmatter_remove(&rm_o, out_dir);
}

static void test_exomatter_raw_deb_in_memory(void) {
    unsigned char control_tar[512 * 4];
    unsigned char data_tar[512 * 5];
    char deb_path[256];
    char work_dir[256];
    char ctrl_dir[512];
    char data_dir[512];
    char check_file[1024];
    FILE *fp;
    const char *deb_ver = "2.0\n";
    const char *ctrl_txt = "Package: rune-test\nVersion: 1.0\nArchitecture: amd64\n";
    const char *payload_txt = "platinum-shield-payload\n";
    runepkg_deb_extract_opts_t eopts;
    runepkg_rm_opts_t rm_o;
    struct stat st_info;
    runepkg_matter_status_t st;

    memset(control_tar, 0, sizeof(control_tar));
    make_tar_header(control_tar, "./control", '0', strlen(ctrl_txt), (mode_t)0644, NULL);
    memcpy(control_tar + 512, ctrl_txt, strlen(ctrl_txt));

    memset(data_tar, 0, sizeof(data_tar));
    make_tar_header(data_tar, "./usr/bin/rune_hello", '0', strlen(payload_txt), (mode_t)0755, NULL);
    memcpy(data_tar + 512, payload_txt, strlen(payload_txt));
    make_tar_header(data_tar + 1024, "./bin/rune_hello", '2', 0, (mode_t)0777, "../usr/bin/rune_hello");

    snprintf(work_dir, sizeof(work_dir), "/tmp/runepkg_exo_test_%ld", (long)getpid());
    snprintf(deb_path, sizeof(deb_path), "/tmp/runepkg_exo_test_%ld.deb", (long)getpid());
    snprintf(ctrl_dir, sizeof(ctrl_dir), "%s/control", work_dir);
    snprintf(data_dir, sizeof(data_dir), "%s/data", work_dir);

    fp = fopen(deb_path, "wb");
    CHECK(fp != NULL, "create synthetic .deb fixture");
    if (fp) {
        fwrite("!<arch>\n", 1, 8, fp);
        fprintf(fp, "%-16s%-12lu%-6u%-6u%-8o%-10lu`\n",
                "debian-binary", 1787702400UL, 0U, 0U, 0100644U, (unsigned long)strlen(deb_ver));
        fwrite(deb_ver, 1, strlen(deb_ver), fp);

        fprintf(fp, "%-16s%-12lu%-6u%-6u%-8o%-10lu`\n",
                "control.tar", 1787702400UL, 0U, 0U, 0100644U, (unsigned long)sizeof(control_tar));
        fwrite(control_tar, 1, sizeof(control_tar), fp);

        fprintf(fp, "%-16s%-12lu%-6u%-6u%-8o%-10lu`\n",
                "data.tar", 1787702400UL, 0U, 0U, 0100644U, (unsigned long)sizeof(data_tar));
        fwrite(data_tar, 1, sizeof(data_tar), fp);
        fclose(fp);
    }

    memset(&eopts, 0, sizeof(eopts));
    eopts.sysroot         = work_dir;
    eopts.control_out_dir = ctrl_dir;
    eopts.data_out_dir    = data_dir;
    eopts.max_total_bytes = 1024U * 1024U;

    st = runepkg_exomatter_extract_deb(deb_path, &eopts);
    CHECK(st == RUNEPKG_MATTER_OK, "exomatter extracts full .deb (debian-binary + control.tar + data.tar)");

    snprintf(check_file, sizeof(check_file), "%s/control", ctrl_dir);
    CHECK(stat(check_file, &st_info) == 0, "control file extracted cleanly");

    snprintf(check_file, sizeof(check_file), "%s/usr/bin/rune_hello", data_dir);
    CHECK(stat(check_file, &st_info) == 0 && (st_info.st_mode & 0777) == 0755, "data payload extracted with mode 0755");

    snprintf(check_file, sizeof(check_file), "%s/bin/rune_hello", data_dir);
    CHECK(lstat(check_file, &st_info) == 0 && S_ISLNK(st_info.st_mode), "in-sysroot relative symlink extracted cleanly");

    unlink(deb_path);
    memset(&rm_o, 0, sizeof(rm_o));
    rm_o.recursive = 1;
    rm_o.force = 1;
    (void)runepkg_voidmatter_remove(&rm_o, work_dir);
}

int main(void) {
    test_oddmatter_pax_and_gnu();
    test_submatter_jail_escape_block();
    test_exomatter_raw_deb_in_memory();

    if (g_failures > 0) {
        fprintf(stderr, "\nStage 2 archive tests FAILED (%d failures)\n", g_failures);
        return 1;
    }
    printf("\nAll Stage 2 archive/stream C89 unit tests PASSED.\n");
    return 0;
}
