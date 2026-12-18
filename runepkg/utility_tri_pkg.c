/******************************************************************************
- Filename:    utility_tri_pkg.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room C89 Tri-Distro Package Engine Public API
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg.h"
#include "utility_tri_pkg_internal.h"
#include "utility_utilities.h"
#include <string.h>

utility_pkg_format_t utility_tri_pkg_probe(const char *filepath) {
    if (!filepath) return UTILITY_PKG_FORMAT_UNKNOWN;

    if (strstr(filepath, ".deb")) return UTILITY_PKG_FORMAT_DEB;
    if (strstr(filepath, ".pkg.tar.zst") || strstr(filepath, ".pkg.tar.xz")) return UTILITY_PKG_FORMAT_ALPM;
    if (strstr(filepath, ".rpm")) return UTILITY_PKG_FORMAT_RPM;

    return UTILITY_PKG_FORMAT_UNKNOWN;
}

utility_error_t utility_tri_pkg_inspect(const char *filepath) {
    utility_pkg_format_t fmt = utility_tri_pkg_probe(filepath);
    switch (fmt) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_inspect(filepath);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_inspect(filepath);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_inspect(filepath);
        default: return UTILITY_ERROR_INVALID_INPUT;
    }
}

utility_error_t utility_tri_pkg_extract(const char *filepath, const char *dest_dir) {
    utility_pkg_format_t fmt = utility_tri_pkg_probe(filepath);
    switch (fmt) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_extract(filepath, dest_dir);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_extract(filepath, dest_dir);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_extract(filepath, dest_dir);
        default: return UTILITY_ERROR_INVALID_INPUT;
    }
}

utility_error_t utility_tri_pkg_pack(const char *source_dir, const char *dest_file, utility_pkg_format_t format) {
    (void)source_dir; (void)dest_file; (void)format;
    /* Stubbed for pack - typically complex build tool logic */
    return UTILITY_ERROR;
}

int utility_tri_pkg_vercmp(const char *v1, const char *v2, utility_pkg_format_t format) {
    switch (format) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_vercmp(v1, v2);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_vercmp(v1, v2);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_vercmp(v1, v2);
        default: return utility_util_compare_versions(v1, v2); /* Fallback */
    }
}

utility_error_t utility_tri_pkg_sink(const char *dest_dir, const char *file_path, const void *data, size_t size) {
    char *full_path;
    FILE *f;

    /* Defensive: Enforce constraints */
    if (utility_validate_path(file_path) != UTILITY_SUCCESS) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    full_path = utility_secure_path_concat(dest_dir, file_path);
    if (!full_path) return UTILITY_ERROR_MEMORY_ALLOCATION;

    /* TODO: canonicalize usrmerge and path creation logic */

    f = fopen(full_path, "wb");
    if (!f) {
        utility_secure_free((void*)&full_path, 0);
        return UTILITY_ERROR;
    }

    if (size > 0 && data) {
        if (fwrite(data, 1, size, f) != size) {
            fclose(f);
            utility_secure_free((void*)&full_path, 0);
            return UTILITY_ERROR;
        }
    }

    fclose(f);
    utility_secure_free((void*)&full_path, 0);
    return UTILITY_SUCCESS;
}
