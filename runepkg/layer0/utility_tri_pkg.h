/******************************************************************************
- Filename:    utility_tri_pkg.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 pure C89 Tri-Distro Package Engine Public ABI
               (uniform tri_repo_ops_t contract, binary-neutral LE pkginfo.bin,
                installed_pkg.bin & mmap autocomplete.bin stores, 4-gate
                pre-write unpack, LIFO uninstall, FHS/ld verification, and
                pluggable white-hat UI theme hook).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_TRI_PKG_H
#define UTILITY_TRI_PKG_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_config.h"
#include "utility_net.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UTILITY_PKG_FORMAT_UNKNOWN = 0,
    UTILITY_PKG_FORMAT_DEB     = 1,
    UTILITY_PKG_FORMAT_ALPM    = 2,
    UTILITY_PKG_FORMAT_RPM     = 3
} utility_pkg_format_t;

/* --- Binary-Neutral Store Records (Explicit 8-byte Alignment, LE on Disk) --- */

#define UTILITY_PKG_NAME_MAX     128
#define UTILITY_PKG_VER_MAX       64
#define UTILITY_PKG_ARCH_MAX      32
#define UTILITY_PKG_FILE_MAX     256

/* 128 + 64 + 32 + 256 + 65 + 7 + 8 = 560 bytes (560 % 8 == 0) */
typedef struct {
    char     name[UTILITY_PKG_NAME_MAX];
    char     version[UTILITY_PKG_VER_MAX];
    char     arch[UTILITY_PKG_ARCH_MAX];
    char     filename[UTILITY_PKG_FILE_MAX];
    char     sha256[65];
    uint8_t  sha256_pad[7];
    uint64_t size;
} utility_pkg_record_t;

/* 128 + 64 + 32 + 256 + 8 + 4 + 4 = 496 bytes (496 % 8 == 0) */
typedef struct {
    char     name[UTILITY_PKG_NAME_MAX];
    char     version[UTILITY_PKG_VER_MAX];
    char     arch[UTILITY_PKG_ARCH_MAX];
    char     manifest[UTILITY_PKG_FILE_MAX];
    uint64_t install_time;
    uint32_t file_count;
    uint32_t flags;
} utility_installed_record_t;

/* Compile-time binary-neutral layout verification (strict C89) */
typedef char utility_check_pkg_record_size_[
    (sizeof(utility_pkg_record_t) == 560 && (sizeof(utility_pkg_record_t) % 8 == 0)) ? 1 : -1
];
typedef char utility_check_installed_record_size_[
    (sizeof(utility_installed_record_t) == 496 && (sizeof(utility_installed_record_t) % 8 == 0)) ? 1 : -1
];

/* --- Pluggable White-Hat UI Theme Hook (Upper layers may override glyphs/colors) --- */

typedef struct {
    const char        *tool_name;
    const char        *banner_prefix;
    const char        *color_primary;
    const char        *color_accent;
    const char        *color_text;
    const char        *color_muted;
    const char        *color_error;
    const char        *color_reset;
    const char *const *bar_glyphs;
    size_t             bar_glyph_count;
    const char        *bar_empty_glyph;
    const char        *arrow_glyph;
    int                bar_width;
} utility_ui_theme_t;

/* Populate default Layer 0 white-hat theme (light blue / cyan / white, ZERO runes) */
void utility_ui_theme_arch_utils(utility_ui_theme_t *out_theme);

/* Format a single progress bar line into out_buf (pure helper for CLI and tests) */
void utility_ui_format_progress(
    const utility_ui_theme_t *theme,
    const char *label,
    double pct,
    int use_ansi,
    char *out_buf,
    size_t out_sz
);

/* Print professional update start / progress / completion lines */
void utility_ui_print_update_start(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *distro_label,
    const char *target_label
);

void utility_ui_print_progress_line(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *label,
    double pct,
    int done
);

/* Returns 1 if ANSI color output is permitted (TTY and NO_COLOR unset/empty). */
int utility_ui_use_color(FILE *out);

/* Clean Blue/Cyan/White batch transaction helpers (auto-strip ANSI when non-TTY or NO_COLOR) */
void utility_ui_print_batch_header(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *distro_label,
    const char *op_label,
    const char *root_path
);

void utility_ui_print_batch_stage(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *stage_msg
);

void utility_ui_print_batch_row(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *pkg_name,
    const char *cur_ver,
    const char *new_ver,
    const char *action_tag
);

void utility_ui_print_batch_complete(
    const utility_ui_theme_t *theme,
    FILE *out,
    uint32_t installed_count,
    uint32_t err_count
);

void utility_ui_print_update_complete(
    const utility_ui_theme_t *theme,
    FILE *out,
    uint32_t pkg_count,
    const char *db_path
);

/* Uniform Distro-Separated Repository & Primitive Install/Remove Contract */
typedef struct {
    utility_distro_id_t distro;
    const char         *name;

    /* Fetch distro repo metadata over utility_net and write pkginfo.bin + autocomplete.bin */
    utility_error_t (*sync_index)(
        const utility_tri_cfg_t *cfg,
        utility_progress_fn progress_cb,
        void *progress_ctx,
        uint32_t *out_pkg_count
    );

    /* Stream-index a local Packages metadata file into pkginfo.bin + autocomplete.bin */
    utility_error_t (*index_from_file)(
        const utility_tri_cfg_t *cfg,
        const char *packages_path,
        uint32_t *out_pkg_count
    );

    /* Resolve package names via pkginfo.bin into distro-blind download jobs */
    utility_error_t (*build_download_jobs)(
        const utility_tri_cfg_t *cfg,
        const char *const *pkg_names,
        size_t pkg_count,
        utility_dl_job_t *out_jobs,
        char (*url_bufs)[UTILITY_CFG_URL_MAX],
        char (*dest_bufs)[UTILITY_CFG_PATH_MAX],
        char (*sha_bufs)[65],
        size_t *out_job_count
    );

    /* 4-Gate Zero-Disk-Touch Primitive Install (Live-Root Latch -> Arch -> SHA256 -> Pre-Write ELF Audit -> Extract -> DB) */
    utility_error_t (*install_primitive)(
        const utility_tri_cfg_t *cfg,
        const char *pkg_path,
        const char *expected_sha256,
        const char *expected_arch
    );

    /* Live-Root Latch -> LIFO Manifest Removal -> Update installed_pkg.bin & installed_autocomplete.bin */
    utility_error_t (*remove_primitive)(
        const utility_tri_cfg_t *cfg,
        const char *pkg_name
    );

    /* Read-only host installed-package import into resolved target root hybrid binary DB */
    utility_error_t (*sync_host)(
        const utility_tri_cfg_t *cfg,
        uint32_t *out_pkg_count
    );
} utility_tri_repo_ops_t;

/* Retrieve uniform distro backend ops (DEBIAN active, FEDORA/ARCH cleanly stubbed) */
const utility_tri_repo_ops_t *utility_tri_pkg_get_ops(utility_distro_id_t distro);

/* Unified tri-distro version comparator (returns <0, 0, >0) */
int utility_tri_vercmp(
    utility_distro_id_t distro,
    const char *v1,
    const char *v2
);

/* Convenience dispatchers */
utility_error_t utility_tri_pkg_sync_index(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    utility_progress_fn progress_cb,
    void *progress_ctx,
    uint32_t *out_pkg_count
);

utility_error_t utility_tri_pkg_sync_host(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    uint32_t *out_pkg_count
);

utility_error_t utility_tri_pkg_install_primitive(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    const char *pkg_path,
    const char *expected_sha256,
    const char *expected_arch
);

utility_error_t utility_tri_pkg_remove_primitive(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    const char *pkg_name
);

/* Callback for zero-copy mmap autocomplete query */
typedef int (*utility_ac_match_fn)(const char *name, void *ctx);

/* Zero-copy mmap O(log N) binary DB queries */
utility_error_t utility_pkginfo_lookup(
    const char *pkginfo_bin_path,
    const char *pkg_name,
    utility_pkg_record_t *out_record
);

utility_error_t utility_installed_pkg_lookup(
    const char *installed_pkg_bin_path,
    const char *pkg_name,
    utility_installed_record_t *out_record
);

utility_error_t utility_ac_query(
    const char *autocomplete_bin_path,
    const char *prefix,
    size_t max_results,
    utility_ac_match_fn cb,
    void *ctx,
    size_t *out_match_count
);

utility_error_t utility_autocomplete_prefix(
    const char *autocomplete_bin_path,
    const char *prefix,
    char (*out_names)[UTILITY_PKG_NAME_MAX],
    size_t max_matches,
    size_t *out_match_count
);

/* Atomic installed package binary-neutral LE store upsert, batch commit & delete */
utility_error_t utility_tri_pkg_record_installed(
    const utility_repo_paths_t *paths,
    const utility_installed_record_t *record
);

utility_error_t utility_tri_pkg_record_installed_batch(
    const utility_repo_paths_t *paths,
    const utility_installed_record_t *records,
    size_t count
);

utility_error_t utility_tri_pkg_remove_installed(
    const utility_repo_paths_t *paths,
    const char *pkg_name
);

/* --- Forward-Compatible RPM Extension Seams (HTTP/1.1-2-3 Pluggable Driver Pattern) --- */
typedef struct {
    uint32_t sig_offset;
    uint32_t sig_index_count;
    uint32_t sig_data_size;
    uint32_t sig_aligned_size;
    uint32_t hdr_offset;
    uint32_t payload_offset;
    char     sig_sha256_header[65];
    int      has_pgp_sig;
    int      has_openpgp_v6_sig;
    uint32_t openpgp_sig_count;
    uint32_t openpgp_sig_bytes;
    int      has_legacy_rsa_sig;
    uint32_t legacy_rsa_sig_bytes;
    char     payload_sha256[65];
    char     payload_sha256_alt[65];
} utility_rpm_sig_info_t;

/* Inspect RPM header & signature metadata (optionally verifying RPMTAG_PAYLOADSHA256 / ALT) */
utility_error_t utility_tri_pkg_rpm_inspect_ex(
    const char *filepath,
    utility_rpm_sig_info_t *out_info,
    int verify_payload
);

typedef utility_error_t (*utility_rpm_sig_verify_fn)(
    const char *rpm_path,
    const utility_rpm_sig_info_t *sig_info,
    void *ctx
);

typedef utility_error_t (*utility_rpm_policy_fn)(
    const char *pkg_name,
    const char *stage,
    const char *detail,
    void *ctx
);

typedef utility_error_t (*utility_rpm_repodata_fn)(
    const char *data_type,
    const char *href,
    const char *checksum,
    void *ctx
);

typedef struct {
    utility_rpm_sig_verify_fn verify_sig;
    void                     *verify_sig_ctx;
    utility_rpm_policy_fn     policy_hook;
    void                     *policy_ctx;
    utility_rpm_repodata_fn   repodata_hook;
    void                     *repodata_ctx;
} utility_rpm_hooks_t;

/* Register optional Layer 2 RPM extension hooks (pass NULL to reset to bare-metal defaults) */
void utility_tri_pkg_rpm_set_hooks(const utility_rpm_hooks_t *hooks);

/* --- Forward-Compatible ALPM / Arch Extension Seams (HTTP/1.1-2-3 Pluggable Driver Pattern) --- */
typedef utility_error_t (*utility_alpm_sig_verify_fn)(
    const char *pkg_path,
    const char *pkg_name,
    const char *pkg_ver,
    void *ctx
);

typedef utility_error_t (*utility_alpm_policy_fn)(
    const char *pkg_name,
    const char *stage,
    const char *detail,
    void *ctx
);

typedef utility_error_t (*utility_alpm_db_fn)(
    const char *repo_name,
    const char *entry_name,
    const char *pkg_ver,
    void *ctx
);

typedef struct {
    utility_alpm_sig_verify_fn verify_sig;
    void                      *verify_sig_ctx;
    utility_alpm_policy_fn     policy_hook;
    void                      *policy_ctx;
    utility_alpm_db_fn         db_hook;
    void                      *db_ctx;
} utility_alpm_hooks_t;

/* Register optional Layer 2 ALPM extension hooks (pass NULL to reset to bare-metal defaults) */
void utility_tri_pkg_alpm_set_hooks(const utility_alpm_hooks_t *hooks);

/* --- Unified Context-Aware Dropdown Shell Completion Engine (runepkg model) --- */
typedef enum {
    UTILITY_COMPLETE_MODE_AUTO      = 0,
    UTILITY_COMPLETE_MODE_ARCHUTILS = 1,
    UTILITY_COMPLETE_MODE_DVF       = 2,
    UTILITY_COMPLETE_MODE_RUNEPKG   = 3,
    UTILITY_COMPLETE_MODE_PACFIEND  = 4,
    UTILITY_COMPLETE_MODE_CRACKPKG  = 5
} utility_complete_mode_t;

/* Callback-first context-aware dropdown suggestions for COMP_LINE / COMP_POINT */
utility_error_t utility_tri_pkg_complete_line_cb(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t default_distro,
    utility_complete_mode_t mode,
    const char *comp_line,
    size_t comp_point,
    size_t max_results,
    utility_ac_match_fn cb,
    void *ctx
);

/* Emit newline-delimited dropdown suggestions for COMP_LINE / COMP_POINT */
utility_error_t utility_tri_pkg_complete_line(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t default_distro,
    utility_complete_mode_t mode,
    const char *comp_line,
    size_t comp_point,
    size_t max_results,
    FILE *out
);

/* Print ready-to-source Bash/Zsh/omniash dropdown completion hook script */
void utility_tri_pkg_print_completion_script(
    const char *tool_name,
    FILE *out
);

/* Pre-write ELF e_machine verification helper (pure C89, zero globals) */
utility_error_t utility_tri_pkg_check_elf_arch(
    const unsigned char *header_buf,
    size_t buf_len,
    const char *expected_deb_arch
);

/* Pure C89 Layer 0 FHS & dynamic linker (ld-linux) symlink reconciler/verifier */
utility_error_t utility_tri_pkg_reconcile_fhs_ld(
    const char *sysroot,
    const char *arch
);

/* --- Existing Public API preserved for full backward compatibility --- */
utility_pkg_format_t utility_tri_pkg_probe(const char *filepath);
utility_error_t utility_tri_pkg_inspect(const char *filepath);
utility_error_t utility_tri_pkg_extract(const char *filepath, const char *dest_dir);
utility_error_t utility_tri_pkg_pack(const char *source_dir, const char *dest_file, utility_pkg_format_t format);
int utility_tri_pkg_vercmp(const char *v1, const char *v2, utility_pkg_format_t format);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_TRI_PKG_H */
