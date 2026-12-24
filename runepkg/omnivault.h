/*******************************************************************************
 * Omnivault / Arch-Utils / Upper Echelon (/INIT)
 * Master Umbrella Header for libomnivault.so, libarchutils.[a|so]
 *
 * - Filename:    omnivault.h
 * - Layer Tier:  Tier 0 / Tier 1 / Tier 2 (Universal Substrate & FFI API)
 * - Language:    ANSI C89 / C99 / C++20 Compatible
 * - Description: Ultimate developer master header exposing configuration engines,
 *                tri-distro package managers (deb, rpm, alpm), clean-room codecs
 *                (zstd, xz, deflate, cpio), networking, mmap DBs, and Echelon FFI bridges.
 *
 * Copyright (C) 2025-2026 Omnivault Development Team.
 * Licensed under the GNU General Public License v3.0 (GPLv3).
 ******************************************************************************/

#ifndef OMNIVAULT_H
#define OMNIVAULT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#if defined(_MSC_VER)
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __declspec(dllexport)
  #else
    #define OMNI_API __declspec(dllimport)
  #endif
#else
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __attribute__((visibility("default")))
  #else
    #define OMNI_API
  #endif
#endif

/* ============================================================================
   1. LAYER 0 / 1 SUBSTRATE & UTILITY HEADERS (arch-utils)
   ============================================================================ */
#include "utility_matter.h"
#include "utility_config.h"
#include "utility_state.h"
#include "utility_stream.h"
#include "utility_package.h"
#include "utility_tri_pkg.h"
#include "utility_net.h"
#include "utility_http_fsm.h"
#include "utility_zstd.h"
#include "utility_xz.h"
#include "utility_deflate.h"
#include "utility_cpio.h"
#include "utility_digestion.h"
#include "utility_defensive.h"
#include "utility_host.h"

/* ============================================================================
   2. UPPER ECHELON & FFI BRIDGE HEADERS (omni_bridge.h)
   ============================================================================ */
#if __has_include("omni_bridge.h")
#include "omni_bridge.h"
#endif

/* ============================================================================
   3. UNIVERSAL FFI ENTRY POINTS & APPLET DISPATCH
   ============================================================================ */
typedef int (*omni_applet_fn)(int argc, char **argv);

OMNI_API int omni_library_init(void);
OMNI_API int omni_dispatch_call(const char *applet_name, int argc, char **argv);
OMNI_API const char* omni_get_version(void);
OMNI_API void omni_print_version(void);
OMNI_API int omni_autocomplete_query(const char *prefix, char ***results_out);

#ifdef __cplusplus
}
#endif

#endif /* OMNIVAULT_H */
