/******************************************************************************
- Filename:    utility_install.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Package installation engine function declarations and entry points
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_INSTALL_H
#define UTILITY_INSTALL_H

#include <stddef.h>
#include "utility_hashtable.h"

int handle_install(const char *deb_file_path);
void handle_install_stdin(void);
void handle_install_listfile(const char *path);

/**
 * @brief Performs a non-interactive installation of a single package as part of a batch.
 */
int utility_install_batch_item(const char *deb_file_path);

/**
 * @brief Executes a maintainer script (preinst, postinst, etc.)
 */
int utility_execute_maintainer_script(const char *script_path, const PkgInfo *pkg_info, const char *action);

/* Sibling .deb install helper: returns 1 if found/installed, 0 if not found, -1 on error. */
int clandestine_handle_install(const char *pkg_name, const char *origin_deb_path,
                               char ***attempted_list, int *attempted_count);

int calculate_optimal_threads(void);

/**
 * @brief Checks if a package (possibly virtual) is provided by any package in the hash table.
 */
int is_package_provided_by_table(utility_hash_table_t *table, const char *pkg_name);

#endif /* UTILITY_INSTALL_H */
