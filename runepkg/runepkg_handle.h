/******************************************************************************
- Filename:    utility_handle.h
- Author:      <michkochris@gmail.com>
- Date:        2026-08-26
- Description: Command request handlers and lifecycle routine function declarations
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_HANDLE_H
#define UTILITY_HANDLE_H

#include "utility_portable.h"
#include "utility_package.h"
#include "utility_hashtable.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Global flags (unique to handle/cli) */
extern int g_force_mode;
extern int g_debug_mode;
extern int g_did_install;

/* Global state tracking table */
extern utility_hash_table_t *installing_packages;

/* Lifecycle */
int utility_init(void);
void utility_cleanup(void);
int utility_update(void);

/* Basic Package Management */
int print_package_data_header(void);
int handle_install(const char *deb_path);
int handle_install_repo_or_file(const char *target_arg);
int handle_install_repo_batch(const char **target_pkgs, int num_pkgs);
void handle_install_stdin(void);
void handle_install_listfile(const char *path);
int handle_remove(const char *package_name);
void handle_remove_stdin(void);
void handle_remove_listfile(const char *path);
void handle_list(const char *pattern);
int handle_status(const char *package_name);
void handle_search(const char *file_pattern);
void handle_list_files(const char *package_name);
int handle_unpack(const char *deb_path, const char *dest_dir);
int handle_md5_check(const char *package_name);
void handle_verify_package(const char *package_name);
void handle_version(void);

/* Build & Packaging */
int handle_build(const char *source_dir, const char *output_name);

/* Configuration & Diagnostics */
void handle_print_config(void);
void handle_print_config_file(void);
void handle_print_pkglist_file(void);
void handle_update_pkglist(void);

/* 70k+ Repository Graph Harvester & Target Dependency Resolver */
int handle_resolve_tree(const char *pkg_name);
int handle_resolve_build_tree(const char *pkg_name);
int handle_resolve_cross_tree(const char *pkg_name);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_HANDLE_H */
