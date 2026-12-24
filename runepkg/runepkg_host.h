/******************************************************************************
- Filename:    utility_host.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Host environment integration and sysroot management function declarations
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_HOST_H
#define RUNEPKG_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

#include "utility_portable.h"
#include <time.h>
#include "utility_package.h"

/**
 * @brief Represents a package record on the host system.
 */
typedef struct {
    char name[256];
    char version[64];
    char architecture[32];
    char status[64];      /* e.g., "installed", "removed", "pending" */
    time_t install_time;
    char install_root[4096];
} HostPackageInfo;

/**
 * @brief Initializes the host integration layer.
 * Detects host architecture, OS, and sets up base environment.
 * @return 0 on success, -1 on failure.
 */
int utility_host_init(void);

/**
 * @brief Synchronizes the host package database with the current system state.
 * Scans the local storage and host environment for consistency.
 * @return 0 on success, -1 on failure.
 */
int utility_host_sync(void);

/**
 * @brief Collects all packages currently installed on the host.
 * @param out_packages Pointer to an array of HostPackageInfo pointers (newly allocated).
 * @param out_count Number of packages found.
 * @return 0 on success, -1 on failure.
 */
int utility_host_collect_installed(HostPackageInfo ***out_packages, int *out_count);

/**
 * @brief Registers a package installation with the host system.
 * @param pkg_info Information about the package being installed.
 * @return 0 on success, -1 on failure.
 */
int utility_host_register_install(const PkgInfo *pkg_info);

/**
 * @brief Unregisters a package removal from the host system.
 * @param pkg_name Name of the package being removed.
 * @return 0 on success, -1 on failure.
 */
int utility_host_unregister_removal(const char *pkg_name);

/**
 * @brief Queries the host for specific package information.
 * @param pkg_name Name of the package to query.
 * @param out_info Pointer to store the result.
 * @return 1 if found, 0 if not, -1 on error.
 */
int utility_host_query_package(const char *pkg_name, HostPackageInfo *out_info);

/**
 * @brief Gets the host system architecture (e.g., "amd64", "arm64").
 * @return A constant string representing the architecture.
 */
const char *utility_host_get_architecture(void);

/**
 * @brief Checks if the current host is running under WSL (Windows Subsystem for Linux).
 * @return 1 if WSL, 0 otherwise.
 */
int utility_host_is_wsl(void);

/**
 * @brief Checks if the current user has host administrative privileges.
 * @return 1 if root/sudo, 0 otherwise.
 */
int utility_host_is_privileged(void);

/**
 * @brief Frees a list of HostPackageInfo pointers returned by collect_installed.
 */
void utility_host_free_package_list(HostPackageInfo **packages, int count);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_HOST_H */
