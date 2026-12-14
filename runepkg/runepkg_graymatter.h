/******************************************************************************
- Filename:    runepkg_graymatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Static C89 <-> C++ ABI FFI bridge exposing the clean-room matter core to C++17 runepkg and runas
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_GRAYMATTER_H
#define RUNEPKG_GRAYMATTER_H

#include "runepkg_matter.h"
#include "runepkg_redmatter.h"

#define RUNEPKG_GRAYMATTER_ABI_VERSION 1U

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned int abi_version;
    const char  *sysroot;
    uint64_t     max_bytes;
    int          preserve_owners;
} runepkg_graymatter_ctx_t;

unsigned int runepkg_graymatter_abi_version(void);

int runepkg_graymatter_extract_deb(
    const runepkg_graymatter_ctx_t *ctx,
    const char                     *deb_path,
    const char                     *control_out_dir,
    const char                     *data_out_dir
);

int runepkg_graymatter_bootstrap_rootfs(
    const runepkg_graymatter_ctx_t *ctx,
    const char                     *target_root,
    const char                     *deb_arch,
    const char                     *gnu_triplet
);

int runepkg_graymatter_repair_sysroot(
    const runepkg_graymatter_ctx_t *ctx,
    const char                     *sysroot,
    int                             repair_dpkg,
    runepkg_redmatter_report_t     *out_report
);

int runepkg_graymatter_sha256_file(const char *path, char out_hex[65]);
int runepkg_graymatter_md5_file(const char *path, char out_hex[33]);

int runepkg_graymatter_dispatch_applet(
    const runepkg_graymatter_ctx_t *ctx,
    const char                     *utility_name,
    int                             argc,
    char                          **argv
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_GRAYMATTER_H */
