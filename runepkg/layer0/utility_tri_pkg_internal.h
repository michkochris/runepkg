/******************************************************************************
- Filename:    utility_tri_pkg_internal.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Tri-Distro Engine Internal VTables, Binary-Neutral DB Writers,
               and Sink API
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_TRI_PKG_INTERNAL_H
#define UTILITY_TRI_PKG_INTERNAL_H

#include "utility_tri_pkg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Centralized defensive sink for writing extracted files */
utility_error_t utility_tri_pkg_sink(const char *dest_dir, const char *file_path, const void *data, size_t size);

/* Shared mkdir -p helper (pure POSIX C89, zero external utilities) */
utility_error_t utility_tri_pkg_mkdir_p(const char *dir_path, mode_t mode);

/* Shared atomic binary-neutral LE repo store writers (pkginfo.bin + autocomplete.bin) */
utility_error_t utility_tri_pkg_write_binary_stores(
    const utility_repo_paths_t *paths,
    utility_pkg_record_t *records,
    size_t count
);

/* Atomic installed package binary-neutral LE store upsert & delete */
utility_error_t utility_tri_pkg_record_installed(
    const utility_repo_paths_t *paths,
    const utility_installed_record_t *record
);

utility_error_t utility_tri_pkg_remove_installed(
    const utility_repo_paths_t *paths,
    const char *pkg_name
);

/* Normalize architecture alias (x86_64 -> amd64, aarch64 -> arm64, etc.) */
const char *utility_tri_pkg_norm_arch(const char *arch);

/* Distro Backend VTables */
extern const utility_tri_repo_ops_t g_utility_tri_deb_ops;
extern const utility_tri_repo_ops_t g_utility_tri_rpm_ops;
extern const utility_tri_repo_ops_t g_utility_tri_alpm_ops;

/* Legacy Backend Interfaces */
utility_error_t utility_tri_pkg_deb_inspect(const char *filepath);
utility_error_t utility_tri_pkg_deb_extract(const char *filepath, const char *dest_dir);
int utility_tri_pkg_deb_vercmp(const char *v1, const char *v2);

utility_error_t utility_tri_pkg_alpm_inspect(const char *filepath);
utility_error_t utility_tri_pkg_alpm_extract(const char *filepath, const char *dest_dir);
int utility_tri_pkg_alpm_vercmp(const char *v1, const char *v2);

utility_error_t utility_tri_pkg_rpm_inspect(const char *filepath);
utility_error_t utility_tri_pkg_rpm_extract(const char *filepath, const char *dest_dir);
int utility_tri_pkg_rpm_vercmp(const char *v1, const char *v2);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_TRI_PKG_INTERNAL_H */
