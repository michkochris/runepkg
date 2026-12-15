/******************************************************************************
- Filename:    utility_graymatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 FFI facade connecting the low-level matter rescue core to C++17 runepkg and runas
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <string.h>

#include "utility_digestion.h"
#include "utility_exomatter.h"
#include "utility_graymatter.h"
#include "utility_nullmatter.h"
#include "utility_protomatter.h"

unsigned int utility_graymatter_abi_version(void) {
    return UTILITY_GRAYMATTER_ABI_VERSION;
}

static int validate_ctx(const utility_graymatter_ctx_t *ctx) {
    if (!ctx) {
        return 1;
    }
    return (ctx->abi_version == 0U || ctx->abi_version == UTILITY_GRAYMATTER_ABI_VERSION) ? 1 : 0;
}

int utility_graymatter_extract_deb(
    const utility_graymatter_ctx_t *ctx,
    const char                     *deb_path,
    const char                     *control_out_dir,
    const char                     *data_out_dir
) {
    utility_deb_extract_opts_t eopts;

    if (!validate_ctx(ctx)) {
        return (int)UTILITY_MATTER_ERR_INVAL;
    }
    memset(&eopts, 0, sizeof(eopts));
    eopts.sysroot         = ctx ? ctx->sysroot : NULL;
    eopts.control_out_dir = control_out_dir;
    eopts.data_out_dir    = data_out_dir;
    eopts.max_total_bytes = ctx ? ctx->max_bytes : 0;
    eopts.preserve_owners = ctx ? ctx->preserve_owners : 0;

    return (int)utility_exomatter_extract_deb(deb_path, &eopts);
}

int utility_graymatter_bootstrap_rootfs(
    const utility_graymatter_ctx_t *ctx,
    const char                     *target_root,
    const char                     *deb_arch,
    const char                     *gnu_triplet
) {
    utility_proto_opts_t popts;

    if (!validate_ctx(ctx)) {
        return (int)UTILITY_MATTER_ERR_INVAL;
    }
    memset(&popts, 0, sizeof(popts));
    popts.deb_arch    = deb_arch;
    popts.gnu_triplet = gnu_triplet;
    popts.usr_merge   = 1;
    popts.seed_dpkg   = 1;

    return (int)utility_protomatter_bootstrap_rootfs(target_root, &popts);
}

int utility_graymatter_repair_sysroot(
    const utility_graymatter_ctx_t *ctx,
    const char                     *sysroot,
    int                             repair_dpkg,
    utility_redmatter_report_t     *out_report
) {
    utility_redmatter_report_t local_rep;
    utility_redmatter_report_t *rep;
    utility_matter_status_t st1;
    utility_matter_status_t st2;

    if (!validate_ctx(ctx)) {
        return (int)UTILITY_MATTER_ERR_INVAL;
    }
    rep = out_report ? out_report : &local_rep;
    st1 = utility_redmatter_scan_symlinks(sysroot, rep, NULL, NULL);
    st2 = utility_redmatter_audit_dpkg_status(sysroot, repair_dpkg, rep);

    if (st1 != UTILITY_MATTER_OK) {
        return (int)st1;
    }
    return (int)st2;
}

int utility_graymatter_sha256_file(const char *path, char out_hex[65]) {
    return (int)utility_digest_file_sha256(path, out_hex);
}

int utility_graymatter_md5_file(const char *path, char out_hex[33]) {
    return (int)utility_digest_file_md5(path, out_hex);
}

int utility_graymatter_dispatch_applet(
    const utility_graymatter_ctx_t *ctx,
    const char                     *utility_name,
    int                             argc,
    char                          **argv
) {
    utility_nullmatter_ctx_t nctx;

    if (!validate_ctx(ctx)) {
        return 1;
    }
    memset(&nctx, 0, sizeof(nctx));
    nctx.sysroot   = ctx ? ctx->sysroot : NULL;
    nctx.max_bytes = ctx ? ctx->max_bytes : 0;
    return utility_nullmatter_dispatch(&nctx, utility_name, argc, argv);
}
