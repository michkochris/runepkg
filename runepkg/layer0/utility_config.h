/******************************************************************************
- Filename:    utility_config.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 pure C89 key=value configuration loader, dynamic path
               expansion (~, ${VAR}, ${pwd}), sysroot DB re-anchoring,
               upper-layer inheritance overlay, and "/" live-root latch.
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_CONFIG_H
#define ARCH_UTILS_UTILITY_CONFIG_H

#include "utility_portable.h"
#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_CFG_PATH_MAX        1024
#define UTILITY_CFG_URL_MAX        4096
#define UTILITY_CFG_STR_MAX          128

#define UTILITY_CONFIG_ENV_VAR      "ARCH_UTILS_CONFIG_PATH"
#define UTILITY_DEFAULT_CONFIG_PATH "/etc/arch-utils/arch-utils-config"

/* Master Layer 0 /srv/lib paths (NEVER /var/lib) */
#define UTILITY_DEFAULT_ARCH_UTILS_DIR "/srv/lib/arch-utils_dir"
#define UTILITY_DEFAULT_DOWNLOAD_DIR   "/srv/lib/arch-utils_dir/download_dir"
#define UTILITY_DEFAULT_CONTROL_DIR    "/srv/lib/arch-utils_dir/control_dir"
#define UTILITY_DEFAULT_BUILD_DIR      "/srv/lib/arch-utils_dir/build_dir"
#define UTILITY_DEFAULT_INSTALL_DIR    "/srv/lib/arch-utils_dir/install_dir"
#define UTILITY_DEFAULT_ARCH_UTILS_DB  "/srv/lib/arch-utils_dir/arch-utils_db"
#define UTILITY_DEFAULT_TARGET_SYSROOT "/srv/lib/arch-utils_dir/target_sysroot"
#define UTILITY_DEFAULT_TARGET_PKGS    "/srv/lib/arch-utils_dir/target_pkgs"
#define UTILITY_DEFAULT_TARGET_ARCH    "amd64:x86_64-linux-gnu"
#define UTILITY_DEFAULT_TARGET_TRIPLET "x86_64-linux-gnu"

#define UTILITY_DEFAULT_DEBIAN_DIR  "/srv/lib/arch-utils_dir/arch-utils_db/deb"
#define UTILITY_DEFAULT_FEDORA_DIR  "/srv/lib/arch-utils_dir/arch-utils_db/rpm"
#define UTILITY_DEFAULT_ARCH_DIR    "/srv/lib/arch-utils_dir/arch-utils_db/arch"
#define UTILITY_DEFAULT_TARGET_ROOT "/srv/lib/arch-utils_dir/install_dir"
#define UTILITY_DEFAULT_MIRROR_URL        "http://deb.debian.org/debian"
#define UTILITY_DEFAULT_FEDORA_MIRROR_URL "https://dl.fedoraproject.org/pub/fedora/linux/releases/43/Everything/x86_64/os"
#define UTILITY_DEFAULT_ARCH_MIRROR_URL   "http://geo.mirror.pkgbuild.com/core/os/x86_64"
#define UTILITY_DEFAULT_ARCH_REPO_NAME    "core"
#define UTILITY_DEFAULT_SUITE             "trixie"
#define UTILITY_DEFAULT_COMPONENT         "main"
#define UTILITY_DEFAULT_ARCH              "amd64"

#define UTILITY_CFG_MIN_THREADS        1
#define UTILITY_CFG_MAX_THREADS       32
#define UTILITY_CFG_DEFAULT_THREADS    4

#define UTILITY_LIVE_ROOT_ENV_VAR   "ARCH_UTILS_ALLOW_LIVE_ROOT"

typedef enum {
    UTILITY_DISTRO_DEBIAN = 0,
    UTILITY_DISTRO_FEDORA = 1,
    UTILITY_DISTRO_ARCH   = 2
} utility_distro_id_t;

/*
 * Explicit Layer 0 configuration context (zero mutable global state).
 * Passed by pointer to utility_net and utility_tri_pkg primitives.
 */
typedef struct {
    char debian_dir[UTILITY_CFG_PATH_MAX];
    char fedora_dir[UTILITY_CFG_PATH_MAX];
    char arch_dir[UTILITY_CFG_PATH_MAX];
    char target_root[UTILITY_CFG_PATH_MAX];
    char mirror_url[UTILITY_CFG_URL_MAX];
    char suite[UTILITY_CFG_STR_MAX];
    char component[UTILITY_CFG_STR_MAX];
    char arch[UTILITY_CFG_STR_MAX];
    int  max_threads;
    int  connect_timeout_ms;
    int  io_timeout_ms;
    int  allow_live_root;
    int  loaded_base;
    int  loaded_overlay;

    /* Master arch-utils-config pathways & behavior settings */
    char arch_utils_dir[UTILITY_CFG_PATH_MAX];
    char download_dir[UTILITY_CFG_PATH_MAX];
    char control_dir[UTILITY_CFG_PATH_MAX];
    char build_dir[UTILITY_CFG_PATH_MAX];
    char install_dir[UTILITY_CFG_PATH_MAX];
    char arch_utils_db[UTILITY_CFG_PATH_MAX];
    char target_sysroot[UTILITY_CFG_PATH_MAX];
    char target_pkgs[UTILITY_CFG_PATH_MAX];
    char target_arch[UTILITY_CFG_STR_MAX];
    char target_triplet[UTILITY_CFG_STR_MAX];
    int  clean_up;
    int  md5_checks;
    char dpkg_host[32];
    char rpm_host[32];
    char pacman_host[32];
    int  gpg_check;

    /* Fedora / RPM mirror URL (HTTP-first for zero-OpenSSL Layer 0 rescue) */
    char fedora_mirror_url[UTILITY_CFG_URL_MAX];

    /* Arch Linux / ALPM mirror URL & repo name (HTTP-first for Layer 0 rescue) */
    char arch_mirror_url[UTILITY_CFG_URL_MAX];
    char arch_repo_name[UTILITY_CFG_STR_MAX];

    /* Internal flags tracking explicit distro-dir overrides & repo-line parsing */
    int  explicit_debian_dir;
    int  explicit_fedora_dir;
    int  explicit_arch_dir;
    int  has_deb_repo_line;
    int  has_rpm_repo_line;
    int  has_arch_repo_line;
} utility_tri_cfg_t;

/*
 * Resolved hybrid binary DB layout for a given distro directory:
 *   <base_dir>/pkginfo.bin                (repo index, binary-neutral LE)
 *   <base_dir>/autocomplete.bin           (repo autocomplete index, mmap)
 *   <base_dir>/installed_pkg.bin          (installed package records, LE)
 *   <base_dir>/installed_autocomplete.bin (installed autocomplete index, mmap)
 *   <base_dir>/installed                  (per-package file manifests)
 *   <base_dir>/cache                      (downloaded package cache)
 */
typedef struct {
    char base_dir[UTILITY_CFG_PATH_MAX];
    char pkginfo_bin[UTILITY_CFG_PATH_MAX];
    char autocomplete_bin[UTILITY_CFG_PATH_MAX];
    char installed_dir[UTILITY_CFG_PATH_MAX];
    char cache_dir[UTILITY_CFG_PATH_MAX];
    char installed_pkg_bin[UTILITY_CFG_PATH_MAX];
    char installed_autocomplete_bin[UTILITY_CFG_PATH_MAX];
} utility_repo_paths_t;

/*
 * Optional callback invoked by utility_tri_cfg_overlay_file() for keys not
 * owned by Layer 0 (e.g. runepkgconfig or future omnivaultconfig keys).
 * Return 0 to continue parsing, non-zero to abort with UTILITY_ERROR_INVALID_INPUT.
 */
typedef int (*utility_cfg_extra_kv_fn)(const char *key, const char *val, void *ctx);

/* Populate cfg with safe non-root /srv/lib defaults. */
void utility_tri_cfg_init(utility_tri_cfg_t *cfg);

/*
 * Expand dynamic path tokens (~, ${VAR}, ${pwd}) into out_buf (pure C89).
 * Strips trailing '/' unless the result is "/".
 */
utility_error_t utility_tri_cfg_expand_path(
    const char *raw_path,
    char *out_buf,
    size_t out_sz
);

/*
 * Parse a target architecture specification ("<arch>:<triplet>" or "<arch>")
 * and update cfg->arch, cfg->target_arch, and cfg->target_triplet.
 * If auto_mount_root != 0, sets cfg->target_root and cfg->install_dir to
 * "/mnt/arch-utils/<arch>" for isolated cross-arch staging.
 */
utility_error_t utility_tri_cfg_set_target_spec(
    utility_tri_cfg_t *cfg,
    const char *spec,
    int auto_mount_root
);

/*
 * Apply a single key=value pair to cfg.
 * If key is recognized by Layer 0, sets *out_recognized = 1 (when non-NULL).
 * Unknown keys leave *out_recognized = 0 and return UTILITY_SUCCESS so overlays
 * can forward them cleanly without error.
 */
utility_error_t utility_tri_cfg_set_kv(
    utility_tri_cfg_t *cfg,
    const char *key,
    const char *val,
    int *out_recognized
);

/*
 * Reset cfg to defaults and load a base key=value config file.
 * Fails if path is NULL or cannot be opened.
 */
utility_error_t utility_tri_cfg_load_file(
    utility_tri_cfg_t *cfg,
    const char *path
);

/*
 * Initialize cfg with defaults and load ARCH_UTILS_CONFIG_PATH (if set in env)
 * or /etc/arch-utils/arch-utils-config if present.
 * Missing default /etc/arch-utils/arch-utils-config is not an error.
 */
utility_error_t utility_tri_cfg_load_default(utility_tri_cfg_t *cfg);

/*
 * Overlay an upper-layer key=value file (e.g. omnivaultconfig / runepkgconfig)
 * onto an already-initialized utility_tri_cfg_t. Recognized Layer 0 keys
 * override base values; non-Layer-0 keys are passed to extra_cb if non-NULL.
 */
utility_error_t utility_tri_cfg_overlay_file(
    utility_tri_cfg_t *cfg,
    const char *path,
    utility_cfg_extra_kv_fn extra_cb,
    void *extra_ctx
);

/*
 * Full inheritance helper:
 *   1. utility_tri_cfg_init(cfg)
 *   2. Load base_path (or ARCH_UTILS_CONFIG_PATH / default config if NULL)
 *   3. If overlay_path != NULL, overlay it on top via extra_cb
 */
utility_error_t utility_tri_cfg_load_stack(
    utility_tri_cfg_t *cfg,
    const char *base_path,
    const char *overlay_path,
    utility_cfg_extra_kv_fn extra_cb,
    void *extra_ctx
);

/*
 * Resolve hybrid binary DB paths for the selected distro.
 * When target_root != "/" and the distro dir was not explicitly overridden,
 * automatically re-anchors the DB inside <target_root>/<arch_utils_db>/{deb,rpm,arch}.
 */
utility_error_t utility_tri_cfg_resolve_paths(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    utility_repo_paths_t *out_paths
);

/*
 * Returns 1 if host-root sync / persistent tracking is enabled for the given
 * distro (deb_host/dpkg_host, rpm_host, arch_host/pacman_host set to yes/auto),
 * or 0 if disabled (no/none).
 */
int utility_tri_cfg_host_sync_enabled(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro
);

/*
 * Gate 1 Hard Live-Root Latch:
 * Canonicalizes cfg->target_root and verifies whether it resolves to "/".
 * If it resolves to "/", sets *out_is_live_root = 1 (when non-NULL) and
 * requires BOTH cfg->allow_live_root == 1 AND
 * getenv("ARCH_UTILS_ALLOW_LIVE_ROOT") == "1", otherwise returns
 * UTILITY_ERR_LIVE_ROOT_BLOCKED.
 */
utility_error_t utility_tri_cfg_check_live_root(
    const utility_tri_cfg_t *cfg,
    int *out_is_live_root
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_CONFIG_H */
