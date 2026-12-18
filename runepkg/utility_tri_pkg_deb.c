/******************************************************************************
- Filename:    utility_tri_pkg_deb.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room C89 Debian Package Backend
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg_internal.h"
#include "utility_utilities.h"

utility_error_t utility_tri_pkg_deb_inspect(const char *filepath) {
    (void)filepath;
    utility_util_log_verbose("Inspecting DEB package: %s\n", filepath);
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_deb_extract(const char *filepath, const char *dest_dir) {
    (void)filepath;
    (void)dest_dir;
    utility_util_log_verbose("Extracting DEB package: %s to %s\n", filepath, dest_dir);
    return UTILITY_SUCCESS;
}

int utility_tri_pkg_deb_vercmp(const char *v1, const char *v2) {
    return utility_util_compare_versions(v1, v2);
}
