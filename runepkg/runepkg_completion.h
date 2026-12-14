/******************************************************************************
- Filename:    runepkg_completion.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Shell auto-completion function declarations and helper definitions
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_COMPLETION_H
#define RUNEPKG_COMPLETION_H

#include "runepkg_portable.h"
#include <limits.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

int is_completion_trigger(char *argv[]);
int prefix_search_and_print(const char *prefix);
int repo_prefix_search_and_print(const char *prefix);
int repo_src_prefix_search_and_print(const char *prefix);
void complete_file_paths(const char *partial);
void complete_target_profiles(const char *partial);
void handle_binary_completion(const char *partial, const char *prev);
void handle_print_auto_pkgs(void);
int runepkg_completion_get_repo_suggestions(const char *search_name, char suggestions[][PATH_MAX], int max_suggestions);

/* Dual-Pipeline FFI Entry Points (Called by omniash / omni_nebula.cc) */
typedef int (*runepkg_complete_cb)(const char *candidate, unsigned char kind, void *ctx);

int runepkg_completion_query_bins(const char *prefix, runepkg_complete_cb cb, void *ctx);
int runepkg_completion_query_paths(const char *partial, runepkg_complete_cb cb, void *ctx);
void runepkg_completion_set_callback(runepkg_complete_cb cb, void *ctx, unsigned char kind);

#define omni_completion_query_bins runepkg_completion_query_bins
#define omni_completion_query_paths runepkg_completion_query_paths
#define omni_completion_set_callback runepkg_completion_set_callback

#endif /* RUNEPKG_COMPLETION_H */
