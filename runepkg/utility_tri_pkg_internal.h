/******************************************************************************
- Filename:    utility_tri_pkg_internal.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Tri-Distro Engine Internal VTables and Sink API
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

/* Backend Interfaces */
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
