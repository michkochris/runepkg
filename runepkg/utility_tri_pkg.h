/******************************************************************************
- Filename:    utility_tri_pkg.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room C89 Tri-Distro Package Engine Public ABI
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_TRI_PKG_H
#define UTILITY_TRI_PKG_H

#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UTILITY_PKG_FORMAT_UNKNOWN = 0,
    UTILITY_PKG_FORMAT_DEB,
    UTILITY_PKG_FORMAT_ALPM,
    UTILITY_PKG_FORMAT_RPM
} utility_pkg_format_t;

/* Probe a file to determine its package format */
utility_pkg_format_t utility_tri_pkg_probe(const char *filepath);

/* Inspect a package and print its metadata */
utility_error_t utility_tri_pkg_inspect(const char *filepath);

/* Extract a package's payload to a destination directory */
utility_error_t utility_tri_pkg_extract(const char *filepath, const char *dest_dir);

/* Pack a directory into a package (format determined by ext) */
utility_error_t utility_tri_pkg_pack(const char *source_dir, const char *dest_file, utility_pkg_format_t format);

/* Compare two version strings according to format rules */
int utility_tri_pkg_vercmp(const char *v1, const char *v2, utility_pkg_format_t format);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_TRI_PKG_H */
