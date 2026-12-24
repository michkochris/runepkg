/******************************************************************************
- Filename:    runas_engine.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Companion Debian source package builder (runas) declarations
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNAS_ENGINE_HPP
#define RUNAS_ENGINE_HPP

#include "runepkg_ffi.h"

#ifdef __cplusplus
extern "C" {
#endif

int runepkg_runas_interleaved_autocomplete(const char *query, char suggestions[][256], int max_suggestions);

#ifdef __cplusplus
}
#endif

#endif /* RUNAS_ENGINE_HPP */
