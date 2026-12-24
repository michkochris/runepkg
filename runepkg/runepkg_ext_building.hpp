/******************************************************************************
- Filename:    runepkg_ext_building.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Standard Debian Source Builder & Toolchain Forge declarations
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_BUILDING_HPP
#define RUNEPKG_EXT_BUILDING_HPP

#include <string>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif

int runepkg_building_unpack_only(const char *target_or_dsc);
int runepkg_building_unpack_and_patch(const char *target_or_dsc);
int runepkg_building_list_subpackages(const char *target_or_dsc);
int runepkg_building_debian_build(const char *target_or_dsc, bool split, const char *subpackage_target);
int runepkg_building_source_build_pipeline(const char *pkg_name, const char *target_arch);
int runepkg_building_matrix_cross_build(const char *dsc_path, const char *target_sysroot);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_EXT_BUILDING_HPP */
