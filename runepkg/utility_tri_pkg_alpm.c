/******************************************************************************
- Filename:    utility_tri_pkg_alpm.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room C89 Arch Linux ALPM Package Backend
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg_internal.h"
#include "utility_utilities.h"

utility_error_t utility_tri_pkg_alpm_inspect(const char *filepath) {
    (void)filepath;
    utility_util_log_verbose("Inspecting ALPM package: %s\n", filepath);
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_alpm_extract(const char *filepath, const char *dest_dir) {
    (void)filepath;
    (void)dest_dir;
    utility_util_log_verbose("Extracting ALPM package: %s to %s\n", filepath, dest_dir);
    return UTILITY_SUCCESS;
}

int utility_tri_pkg_alpm_vercmp(const char *v1, const char *v2) {
    return utility_util_compare_versions(v1, v2); /* Proper ALPM cmp to be implemented */
}
