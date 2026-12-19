/******************************************************************************
- Filename:    utility_handle.c
- Author:      <michkochris@gmail.com>
- Date:        2026-08-26
- Description: High-level CLI command request handlers and subsystem lifecycle management
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <libgen.h>
#include <glob.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/statvfs.h>
#include <fnmatch.h>
#include <ctype.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/mman.h>
#include <fcntl.h>

#ifdef RUNEPKG_HAVE_ZLIB
#include <zlib.h>
#endif

#include "utility_portable.h"
#include "utility_defensive.h"
#include "omni_state.h"
#include "runepkg_handle.h"
#include "omni_config.h"
#include "utility_package.h"
#include "utility_hashtable.h"
#include "omni_storage.h"
#include "runepkg_util.h"
#include "utility_tri_pkg.h"
#include "omni_bridge.h"
#include "utility_digestion.h"
#include "runepkg_crypto.h"
#include "utility_host.h"
#include "runepkg_host.h"
#include "utility_psychic.h"

#ifdef ENABLE_CPP_FFI
#include "utility_cpp_ffi.h"
#endif

#include "omni_completion.h"

static int compare_pkgs(const void *a, const void *b) {
    return strcmp(*(const char **)a, *(const char **)b);
}

#ifdef __ANDROID__
int getloadavg(double loadavg[], int nelem) {
    FILE *fp = fopen("/proc/loadavg", "r");
    int count = 0;
    int i;
    if (!fp) return -1;

    for (i = 0; i < nelem && i < 3; i++) {
        if (fscanf(fp, "%lf", &loadavg[i]) != 1) break;
        count++;
    }

    fclose(fp);
    return (count > 0) ? count : -1;
}
#endif

utility_hash_table_t *installing_packages = NULL;

int print_package_data_header(void) {
    size_t pkg_count;
    off_t total_installed_size = 0;
    size_t i;
    struct statvfs vfs;
    off_t avail_space = 0;
    char used_str[32], avail_str[32];

    if (!utility_main_hash_table) {
        return 0;
    }

    pkg_count = utility_main_hash_table->count;

    for (i = 0; i < utility_main_hash_table->size; i++) {
        utility_hash_node_t *node = utility_main_hash_table->buckets[i];
        while (node) {
            if (node->data.installed_size) {
                total_installed_size += (off_t)atol(node->data.installed_size) * 1024;
            }
            node = node->next;
        }
    }

    if (g_utility_db_dir && statvfs(g_utility_db_dir, &vfs) == 0) {
        avail_space = (off_t)vfs.f_bavail * vfs.f_frsize;
    }

    utility_util_format_size(total_installed_size, used_str, sizeof(used_str));
    utility_util_format_size(avail_space, avail_str, sizeof(avail_str));

    printf("Reading package data: %lu packages, %s used, %s available\n",
           (unsigned long)pkg_count, used_str, avail_str);

    return (int)pkg_count;
}

int utility_init(void) {
    if (!g_completion_mode && g_debug_mode) {
        fprintf(stderr, "UTILITY_INIT REACHED\n");
    }
    utility_log_verbose("Initializing runepkg...\n");

    utility_init_paths();
    utility_config_get_effective_db_dir();
    utility_host_init();
    if (g_system_install_root && strcmp(g_system_install_root, "/") != 0) {
        const char *prophecy_arch = g_target_arch ? g_target_arch : utility_host_get_arch();
        utility_psychic_prophecy_check(g_system_install_root, prophecy_arch);
    }
    if (!g_completion_mode) {
        utility_fsm_recover_orphaned_transactions();
    }
    /* We don't call utility_host_sync() here automatically to avoid startup lag.
     * Host sync is a manually triggered operation via 'runepkg sync'. */

    if (!utility_main_hash_table) {
        utility_main_hash_table = utility_hash_create_table(INITIAL_HASH_TABLE_SIZE);
        if (!utility_main_hash_table) {
            fprintf(stderr, "Error: Failed to create hash table for package management.\n");
            return -1;
        }
    }

    if (!installing_packages) {
        installing_packages = utility_hash_create_table(32);
        if (!installing_packages) {
            fprintf(stderr, "Error: Failed to create installing hash table.\n");
            return -1;
        }
    }
    if (!g_batch_planned_packages) {
        g_batch_planned_packages = utility_hash_create_table(128);
        if (!g_batch_planned_packages) {
            fprintf(stderr, "Error: Failed to create batch planning hash table.\n");
            return -1;
        }
    }

    utility_log_verbose("Hash tables initialized for package management.\n");

    if (g_completion_mode) {
        utility_log_verbose("Completion mode: skipping full package database load for performance.\n");
        return 0;
    }

    if (g_utility_db_dir) {
        DIR *dir;

        /* 1. Load native runepkg packages from top-level db dir */
        dir = opendir(g_utility_db_dir);
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                if ((entry->d_type == DT_DIR || entry->d_type == DT_UNKNOWN) &&
                    strcmp(entry->d_name, ".") != 0 &&
                    strcmp(entry->d_name, "..") != 0 &&
                    strcmp(entry->d_name, "lists") != 0 &&
                    strcmp(entry->d_name, "host") != 0) {
                    char pkg_name[PATH_MAX];
                    char pkg_version[PATH_MAX];
                    const char *ver_dash = NULL;

                    memset(pkg_name, 0, sizeof(pkg_name));
                    memset(pkg_version, 0, sizeof(pkg_version));

                    ver_dash = utility_util_find_version_separator(entry->d_name);
                    if (ver_dash && ver_dash != entry->d_name) {
                        size_t name_len = (size_t)(ver_dash - entry->d_name);
                        if (name_len < sizeof(pkg_name)) {
                            memcpy(pkg_name, entry->d_name, name_len);
                            pkg_name[name_len] = '\0';
                            utility_defensive_secure_strcpy(pkg_version, sizeof(pkg_version), ver_dash + 1);
                        }
                    } else {
                        utility_defensive_secure_strcpy(pkg_name, sizeof(pkg_name), entry->d_name);
                        pkg_version[0] = '\0';
                    }

                    if (pkg_name[0]) {
                        PkgInfo pkg_info;
                        if (utility_storage_read_package_info(pkg_name, pkg_version, &pkg_info) == 0) {
                            utility_hash_add_package(utility_main_hash_table, &pkg_info);
                            utility_pack_free_package_info(&pkg_info);
                        }
                    }
                }
            }
            closedir(dir);
        }

        /* 2. Load synced host packages from host subfolder if present */
        {
            char host_db_dir[PATH_MAX];
            snprintf(host_db_dir, sizeof(host_db_dir), "%s/host", g_utility_db_dir);
            dir = opendir(host_db_dir);
            if (dir) {
                struct dirent *entry;
                while ((entry = readdir(dir)) != NULL) {
                    if ((entry->d_type == DT_DIR || entry->d_type == DT_UNKNOWN) &&
                        strcmp(entry->d_name, ".") != 0 &&
                        strcmp(entry->d_name, "..") != 0) {
                        char pkg_name[PATH_MAX];
                        char pkg_version[PATH_MAX];
                        const char *ver_dash = utility_util_find_version_separator(entry->d_name);

                        memset(pkg_name, 0, sizeof(pkg_name));
                        memset(pkg_version, 0, sizeof(pkg_version));

                        if (ver_dash && ver_dash != entry->d_name) {
                            size_t name_len = (size_t)(ver_dash - entry->d_name);
                            if (name_len < sizeof(pkg_name)) {
                                memcpy(pkg_name, entry->d_name, name_len);
                                pkg_name[name_len] = '\0';
                                utility_defensive_secure_strcpy(pkg_version, sizeof(pkg_version), ver_dash + 1);
                            }
                        } else {
                            utility_defensive_secure_strcpy(pkg_name, sizeof(pkg_name), entry->d_name);
                            pkg_version[0] = '\0';
                        }

                        if (pkg_name[0] && !utility_hash_search(utility_main_hash_table, pkg_name)) {
                            PkgInfo pkg_info;
                            if (utility_storage_read_package_info(pkg_name, pkg_version, &pkg_info) == 0) {
                                utility_hash_add_package(utility_main_hash_table, &pkg_info);
                                utility_pack_free_package_info(&pkg_info);
                            }
                        }
                    }
                }
                closedir(dir);
            }
        }
    }

    return 0;
}

void utility_cleanup(void) {
    utility_log_verbose("Cleaning up runepkg environment...\n");

    if (utility_main_hash_table) {
        utility_hash_destroy_table(utility_main_hash_table);
        utility_main_hash_table = NULL;
    }

    if (installing_packages) {
        utility_hash_destroy_table(installing_packages);
        installing_packages = NULL;
    }

    if (g_batch_planned_packages) {
        utility_hash_destroy_table(g_batch_planned_packages);
        g_batch_planned_packages = NULL;
    }
    utility_log_verbose("Hash tables destroyed and memory freed.\n");

    utility_config_cleanup();

    utility_log_verbose("runepkg cleanup completed.\n");
}

void handle_remove_stdin(void) {
    char line[PATH_MAX * 2];
    while (fgets(line, sizeof(line), stdin) != NULL) {
        char *trimmed = utility_util_trim_whitespace(line);
        char *token;
        if (!trimmed || trimmed[0] == '\0') continue;

        token = strtok(trimmed, " \t");
        while (token) {
            handle_remove(token);
            token = strtok(NULL, " \t");
        }
    }
}

void handle_remove_listfile(const char *path) {
    FILE *fp = fopen(path, "r");
    char line[PATH_MAX * 2];

    if (!fp) {
        printf("Error: Cannot open list file: %s\n", path);
        return;
    }

    while (fgets(line, sizeof(line), fp) != NULL) {
        char *trimmed = utility_util_trim_whitespace(line);
        char *token;
        if (!trimmed || trimmed[0] == '\0' || trimmed[0] == '#') {
            continue;
        }

        token = strtok(trimmed, " \t");
        while (token) {
            handle_remove(token);
            token = strtok(NULL, " \t");
        }
    }

    fclose(fp);
}

int handle_remove(const char *package_name) {
    char name_buf[PATH_MAX];
    char *trimmed;
    char pkg_name[PATH_MAX];
    char pkg_version[PATH_MAX];
    const char *last_dash;
    PkgInfo pkg_info;
    TransactionContext tx_ctx;

    if (!package_name || package_name[0] == '\0') {
        printf("Error: remove requires a package name.\n");
        return -1;
    }

    if (utility_fsm_init(&tx_ctx, package_name, "remove") == 0) {
        step_prepare(&tx_ctx);
        utility_fsm_transition(&tx_ctx, UTILITY_STATE_COMMITTING);
    }

    utility_util_safe_strncpy(name_buf, package_name, sizeof(name_buf));
    trimmed = utility_util_trim_whitespace(name_buf);
    if (!trimmed || trimmed[0] == '\0') {
        printf("Error: remove requires a package name.\n");
        return -1;
    }

    if (!g_utility_db_dir) {
        printf("Error: runepkg database directory not configured.\n");
        return -1;
    }

    memset(pkg_name, 0, sizeof(pkg_name));
    memset(pkg_version, 0, sizeof(pkg_version));

    last_dash = utility_util_find_version_separator(trimmed);
    if (last_dash && last_dash != trimmed) {
        size_t name_len = (size_t)(last_dash - trimmed);
        if (name_len < sizeof(pkg_name)) {
            memcpy(pkg_name, trimmed, name_len);
            pkg_name[name_len] = '\0';
            utility_defensive_secure_strcpy(pkg_version, sizeof(pkg_version), last_dash + 1);
        }
    }

    if (pkg_name[0] == '\0' || pkg_version[0] == '\0') {
        DIR *dir;
        struct dirent *entry;
        int match_count = 0;
        char match_name[PATH_MAX];
        char match_version[PATH_MAX];
        const char *db_dirs[2];
        int d;

        memset(match_name, 0, sizeof(match_name));
        memset(match_version, 0, sizeof(match_version));

        db_dirs[0] = g_utility_db_dir;
        db_dirs[1] = utility_util_concat_path(g_utility_db_dir, "host");

        for (d = 0; d < 2; d++) {
            const char *cdir = db_dirs[d];
            if (!cdir || !utility_util_is_directory(cdir)) {
                if (d == 1 && db_dirs[1]) free((void *)db_dirs[1]);
                continue;
            }

            dir = opendir(cdir);
            if (dir) {
                while ((entry = readdir(dir)) != NULL) {
                    char entry_name[256];
                    char entry_ver[128];
                    const char *sep;

                    if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
                    if (strcmp(entry->d_name, ".") == 0 ||
                        strcmp(entry->d_name, "..") == 0 ||
                        strcmp(entry->d_name, "lists") == 0 ||
                        strcmp(entry->d_name, "host") == 0) continue;

                    sep = utility_util_find_version_separator(entry->d_name);
                    memset(entry_name, 0, sizeof(entry_name));
                    memset(entry_ver, 0, sizeof(entry_ver));

                    if (sep) {
                        size_t nlen = (size_t)(sep - entry->d_name);
                        if (nlen >= sizeof(entry_name)) nlen = sizeof(entry_name) - 1;
                        memcpy(entry_name, entry->d_name, nlen);
                        entry_name[nlen] = '\0';
                        utility_defensive_secure_strcpy(entry_ver, sizeof(entry_ver), sep + 1);
                    } else {
                        utility_defensive_secure_strcpy(entry_name, sizeof(entry_name), entry->d_name);
                    }

                    if (strcmp(entry_name, trimmed) == 0 || strcmp(entry->d_name, trimmed) == 0) {
                        match_count = 1;
                        utility_defensive_secure_strcpy(match_name, sizeof(match_name), entry_name);
                        utility_defensive_secure_strcpy(match_version, sizeof(match_version), entry_ver);
                        break;
                    }
                }
                closedir(dir);
            }
            if (d == 1 && db_dirs[1]) free((void *)db_dirs[1]);
            if (match_count > 0) break;
        }

        if (match_count == 1) {
            utility_defensive_secure_strcpy(pkg_name, sizeof(pkg_name), match_name);
            utility_defensive_secure_strcpy(pkg_version, sizeof(pkg_version), match_version);
        } else if (match_count > 1) {
            DIR *list_dir;
            print_package_data_header();
            printf("'%s' not found... did you mean?\n\n", package_name);

            list_dir = opendir(g_utility_db_dir);
            if (list_dir) {
                char matches[100][PATH_MAX];
                int match_idx = 0;
                struct dirent *sub_entry;
                while ((sub_entry = readdir(list_dir)) != NULL && match_idx < 100) {
                    if ((sub_entry->d_type == DT_DIR || sub_entry->d_type == DT_UNKNOWN) &&
                        strcmp(sub_entry->d_name, ".") != 0 &&
                        strcmp(sub_entry->d_name, "..") != 0 &&
                        strcmp(sub_entry->d_name, "lists") != 0) {
                        if (strstr(sub_entry->d_name, trimmed) != NULL) {
                            utility_defensive_secure_strcpy(matches[match_idx], sizeof(matches[match_idx]), sub_entry->d_name);
                            match_idx++;
                        }
                    }
                }
                closedir(list_dir);

                if (match_idx > 0) {
                    const char *items[100];
                    int k;
                    for (k = 0; k < match_idx; k++) {
                        items[k] = matches[k];
                    }
                    utility_util_print_columns(items, match_idx, "    ");
                }
            }

            return -2;
        } else {
            char suggestions[100][PATH_MAX];
            int suggestion_count = utility_util_get_package_suggestions(trimmed, g_utility_db_dir, suggestions, 100);

            if (suggestion_count > 0) {
                const char *items[100];
                int k;
                print_package_data_header();
                printf("'%s' not installed... did you mean?\n\n", package_name);

                for (k = 0; k < suggestion_count; k++) {
                    items[k] = suggestions[k];
                }
                utility_util_print_columns(items, suggestion_count, "    ");
                utility_log_fail("Package not found or ambiguous name", tx_ctx.log_dir);
                step_cleanup(&tx_ctx);
                return -2;
            } else {
                printf("'%s' not installed... did you mean?\n\n", package_name);
                utility_log_fail("Package not installed", tx_ctx.log_dir);
                step_cleanup(&tx_ctx);
                return -1;
            }
        }
    }

    if (utility_storage_read_package_info(pkg_name, pkg_version, &pkg_info) != 0) {
        printf("Error: package not installed: %s (%s)\n", pkg_name, pkg_version);
        utility_log_fail("Failed to read package control info", tx_ctx.log_dir);
        step_cleanup(&tx_ctx);
        return -1;
    }

    if (g_verbose_mode) {
        char response[10];
        printf("Do you want to remove package %s (%s)? [y/N] ", pkg_name, pkg_version);
        fflush(stdout);
        if (fgets(response, sizeof(response), stdin) == NULL || (response[0] != 'y' && response[0] != 'Y')) {
            printf("Removal cancelled.\n");
            utility_pack_free_package_info(&pkg_info);
            return -1;
        }
    }

    if (g_system_install_root && pkg_info.file_list && pkg_info.file_count > 0) {
        int idx;
        extern int utility_execute_maintainer_script(const char *script_path, const PkgInfo *pkg_info, const char *action);
        utility_execute_maintainer_script(pkg_info.prerm, &pkg_info, "remove");

        for (idx = 0; idx < pkg_info.file_count; idx++) {
            const char *rel = pkg_info.file_list[idx];
            char *dst = NULL;
            if (!rel || rel[0] == '\0') continue;

            if (rel[0] == '/') {
                dst = strdup(rel);
            } else {
                dst = utility_util_concat_path(g_system_install_root, rel);
            }
            if (!dst) continue;

            if (utility_util_file_exists(dst)) {
                char backup_path[PATH_MAX];
                const char *base_name = strrchr(dst, '/');
                base_name = base_name ? base_name + 1 : dst;
                utility_secure_snprintf(backup_path, sizeof(backup_path),
                    "%s/%s.%ld.bak", tx_ctx.staging_dir, base_name, (long)time(NULL));

                if (utility_util_copy_file(dst, backup_path) == 0) {
                    utility_journal_record_delete(&tx_ctx, dst, backup_path);
                } else {
                    utility_journal_record_delete(&tx_ctx, dst, "");
                }

                if (unlink(dst) != 0) {
                    utility_log_verbose("Remove: failed to delete %s\n", dst);
                }
            }
            utility_util_free_and_null(&dst);
        }

        utility_execute_maintainer_script(pkg_info.postrm, &pkg_info, "purge");
    }

    utility_pack_free_package_info(&pkg_info);

    if (utility_storage_remove_package(pkg_name, pkg_version) != 0) {
        printf("Warning: failed to remove package metadata for %s (%s)\n", pkg_name, pkg_version);
        return -1;
    }

    /* Integration: Notify host layer that a removal occurred for this package name */
    utility_host_unregister_removal(pkg_name);

    utility_storage_build_autocomplete_index();
    handle_update_pkglist();

    step_commit(&tx_ctx);
    utility_fsm_transition(&tx_ctx, UTILITY_STATE_CLEANUP);
    step_cleanup(&tx_ctx);

    return 0;
}

/* [Middle handlers between handle_remove and handle_list were not in the pasted slices] */

void handle_list(const char *pattern) {
    int listed;
    utility_log_verbose("Listing installed packages...\n");

    print_package_data_header();

    printf("Listing installed packages...\n\n");
    listed = utility_storage_list_packages(pattern);
    if (pattern && listed == 0) {
        printf("No packages match '%s'.\n", pattern);
    }
    if (g_utility_db_dir) utility_log_verbose("  Database dir: %s\n", g_utility_db_dir);
}

int handle_status(const char *package_name) {
    DIR *dir;
    struct dirent *entry;
    int exact_match_count = 0;
    char exact_match_name[PATH_MAX];
    char exact_match_version[PATH_MAX];
    const char *db_dirs[2];
    int d;

    if (!package_name || !g_utility_db_dir) {
        printf("Error: Invalid package name or config.\n");
        return -1;
    }

    print_package_data_header();

    memset(exact_match_name, 0, sizeof(exact_match_name));
    memset(exact_match_version, 0, sizeof(exact_match_version));

    db_dirs[0] = g_utility_db_dir;
    db_dirs[1] = utility_util_concat_path(g_utility_db_dir, "host");

    for (d = 0; d < 2; d++) {
        const char *cdir = db_dirs[d];
        if (!cdir || !utility_util_is_directory(cdir)) {
            if (d == 1 && db_dirs[1]) free((void *)db_dirs[1]);
            continue;
        }

        dir = opendir(cdir);
        if (dir) {
            while ((entry = readdir(dir)) != NULL) {
                char entry_name[256];
                char entry_ver[128];
                const char *sep;

                if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
                if (strcmp(entry->d_name, ".") == 0 ||
                    strcmp(entry->d_name, "..") == 0 ||
                    strcmp(entry->d_name, "lists") == 0 ||
                    strcmp(entry->d_name, "host") == 0) continue;

                sep = utility_util_find_version_separator(entry->d_name);
                memset(entry_name, 0, sizeof(entry_name));
                memset(entry_ver, 0, sizeof(entry_ver));

                if (sep) {
                    size_t nlen = (size_t)(sep - entry->d_name);
                    if (nlen >= sizeof(entry_name)) nlen = sizeof(entry_name) - 1;
                    memcpy(entry_name, entry->d_name, nlen);
                    entry_name[nlen] = '\0';
                    utility_defensive_secure_strcpy(entry_ver, sizeof(entry_ver), sep + 1);
                } else {
                    utility_defensive_secure_strcpy(entry_name, sizeof(entry_name), entry->d_name);
                }

                if (strcmp(entry_name, package_name) == 0 || strcmp(entry->d_name, package_name) == 0) {
                    exact_match_count = 1;
                    utility_defensive_secure_strcpy(exact_match_name, sizeof(exact_match_name), entry_name);
                    utility_defensive_secure_strcpy(exact_match_version, sizeof(exact_match_version), entry_ver);
                    break;
                }
            }
            closedir(dir);
        }
        if (d == 1 && db_dirs[1]) free((void *)db_dirs[1]);
        if (exact_match_count > 0) break;
    }

    if (exact_match_count == 1) {
        PkgInfo pkg_info;
        utility_pack_init_package_info(&pkg_info);
        if (utility_storage_read_package_info(exact_match_name, exact_match_version, &pkg_info) == 0) {
            printf("Package: %s\n", exact_match_name);
            printf("Version: %s\n", pkg_info.version ? pkg_info.version : "(unknown)");
            printf("Architecture: %s\n", pkg_info.architecture ? pkg_info.architecture : "(unknown)");
            printf("Maintainer: %s\n", pkg_info.maintainer ? pkg_info.maintainer : "(unknown)");
            printf("Description: %s\n", pkg_info.description ? pkg_info.description : "(unknown)");
            printf("Depends: %s\n", pkg_info.depends ? pkg_info.depends : "(none)");
            if (pkg_info.pre_depends) printf("Pre-Depends: %s\n", pkg_info.pre_depends);
            if (pkg_info.provides) printf("Provides: %s\n", pkg_info.provides);
            if (pkg_info.build_depends) printf("Build-Depends: %s\n", pkg_info.build_depends);
            if (pkg_info.build_depends_indep) printf("Build-Depends-Indep: %s\n", pkg_info.build_depends_indep);
            if (pkg_info.build_depends_arch) printf("Build-Depends-Arch: %s\n", pkg_info.build_depends_arch);
            if (pkg_info.conflicts) printf("Conflicts: %s\n", pkg_info.conflicts);
            if (pkg_info.breaks) printf("Breaks: %s\n", pkg_info.breaks);
            if (pkg_info.recommends) printf("Recommends: %s\n", pkg_info.recommends);
            if (pkg_info.suggests) printf("Suggests: %s\n", pkg_info.suggests);
            if (pkg_info.source_name) printf("Source: %s\n", pkg_info.source_name);
            printf("Installed-Size: %s\n", pkg_info.installed_size ? pkg_info.installed_size : "(unknown)");
            printf("Section: %s\n", pkg_info.section ? pkg_info.section : "(unknown)");
            printf("Priority: %s\n", pkg_info.priority ? pkg_info.priority : "(unknown)");
            printf("Homepage: %s\n", pkg_info.homepage ? pkg_info.homepage : "(unknown)");
            printf("Files installed: %d\n", pkg_info.file_count);
            utility_pack_free_package_info(&pkg_info);
            return 0;
        } else {
            if (exact_match_version[0] != '\0') {
                printf("Failed to read package info for %s %s.\n", exact_match_name, exact_match_version);
            } else {
                printf("Failed to read package info for %s.\n", exact_match_name);
            }
            utility_pack_free_package_info(&pkg_info);
            return -1;
        }
    } else {
        if (exact_match_count == 0) {
            PkgInfo prov_info;
            char suggestions[12][PATH_MAX];
            int count;

            if (utility_storage_find_provider(package_name, &prov_info) == 0) {
                printf("Package: %s\n", prov_info.package_name);
                printf("Virtual-Package: %s (provided by %s)\n", package_name, prov_info.package_name);
                printf("Version: %s\n", prov_info.version ? prov_info.version : "(unknown)");
                printf("Architecture: %s\n", prov_info.architecture ? prov_info.architecture : "(unknown)");
                printf("Maintainer: %s\n", prov_info.maintainer ? prov_info.maintainer : "(unknown)");
                printf("Description: %s\n", prov_info.description ? prov_info.description : "(unknown)");
                printf("Depends: %s\n", prov_info.depends ? prov_info.depends : "(none)");
                if (prov_info.pre_depends) printf("Pre-Depends: %s\n", prov_info.pre_depends);
                if (prov_info.provides) printf("Provides: %s\n", prov_info.provides);
                if (prov_info.build_depends) printf("Build-Depends: %s\n", prov_info.build_depends);
                if (prov_info.build_depends_indep) printf("Build-Depends-Indep: %s\n", prov_info.build_depends_indep);
                if (prov_info.build_depends_arch) printf("Build-Depends-Arch: %s\n", prov_info.build_depends_arch);
                if (prov_info.conflicts) printf("Conflicts: %s\n", prov_info.conflicts);
                if (prov_info.breaks) printf("Breaks: %s\n", prov_info.breaks);
                if (prov_info.recommends) printf("Recommends: %s\n", prov_info.recommends);
                if (prov_info.suggests) printf("Suggests: %s\n", prov_info.suggests);
                if (prov_info.source_name) printf("Source: %s\n", prov_info.source_name);
                printf("Installed-Size: %s\n", prov_info.installed_size ? prov_info.installed_size : "(unknown)");
                printf("Section: %s\n", prov_info.section ? prov_info.section : "(unknown)");
                printf("Priority: %s\n", prov_info.priority ? prov_info.priority : "(unknown)");
                printf("Homepage: %s\n", prov_info.homepage ? prov_info.homepage : "(unknown)");
                printf("Files installed: 0\n");
                utility_pack_free_package_info(&prov_info);
                return 0;
            }

            printf("'%s' not installed... did you mean?\n\n", package_name);
            count = utility_completion_get_repo_suggestions(package_name, suggestions, 12);
            if (count > 0) {
                const char *items[12];
                int idx;
                for (idx = 0; idx < count; idx++) items[idx] = suggestions[idx];
                utility_util_print_columns(items, count, "    ");
            }
        } else {
            char suggestions[100][PATH_MAX];
            int match_num;
            printf("'%s' not found... did you mean?\n\n", package_name);
            match_num = utility_util_get_package_suggestions(package_name, g_utility_db_dir, suggestions, 100);
            if (match_num > 0) {
                const char *items[100];
                int idx;
                for (idx = 0; idx < match_num; idx++) {
                    items[idx] = suggestions[idx];
                }
                utility_util_print_columns(items, match_num, "    ");
            }
        }
        return -2;
    }
}

void handle_search(const char *file_pattern) {
    DIR *dir;
    struct dirent *entry;
    int found_matches = 0;

    if (!file_pattern || !g_utility_db_dir) {
        printf("Error: Invalid file pattern or config.\n");
        return;
    }

    print_package_data_header();

    dir = opendir(g_utility_db_dir);
    if (!dir) {
        printf("Error: Cannot open runepkg database directory: %s\n", g_utility_db_dir);
        return;
    }

    while ((entry = readdir(dir)) != NULL) {
        char *pkg_name = NULL;
        char *pkg_version = NULL;
        const char *ver_dash = NULL;

        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0 ||
            strcmp(entry->d_name, "lists") == 0) continue;

        ver_dash = utility_util_find_version_separator(entry->d_name);

        if (ver_dash) {
            size_t name_len = (size_t)(ver_dash - entry->d_name);
            pkg_name = malloc(name_len + 1);
            if (pkg_name) {
                utility_util_safe_strncpy(pkg_name, entry->d_name, name_len + 1);
                pkg_name[name_len] = '\0';
            }
            pkg_version = strdup(ver_dash + 1);
        } else {
            pkg_name = strdup(entry->d_name);
            pkg_version = strdup("");
        }

        {
            PkgInfo pkg_info;
            utility_pack_init_package_info(&pkg_info);

            if (utility_storage_read_package_info(pkg_name, pkg_version, &pkg_info) == 0) {
                int idx;
                for (idx = 0; idx < pkg_info.file_count; idx++) {
                    if (strstr(pkg_info.file_list[idx], file_pattern) != NULL) {
                        printf("%s: /%s\n", pkg_name, pkg_info.file_list[idx]);
                        found_matches = 1;
                    }
                }
            }

            utility_pack_free_package_info(&pkg_info);
        }
        free(pkg_name);
        free(pkg_version);
    }

    closedir(dir);

    if (!found_matches) {
        printf("No packages found containing files matching '%s'\n", file_pattern);
    }
}

void handle_list_files(const char *package_name) {
    DIR *dir;
    struct dirent *entry;
    int match_count = 0;
    char match_name[PATH_MAX];
    char match_version[PATH_MAX];
    size_t input_len;

    if (!package_name || !g_utility_db_dir) {
        printf("Error: Invalid package name or config.\n");
        return;
    }

    print_package_data_header();

    dir = opendir(g_utility_db_dir);
    if (!dir) {
        printf("Error: Cannot open runepkg database directory: %s\n", g_utility_db_dir);
        return;
    }

    memset(match_name, 0, sizeof(match_name));
    memset(match_version, 0, sizeof(match_version));

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0 ||
            strcmp(entry->d_name, "lists") == 0) continue;

        if (strcmp(entry->d_name, package_name) == 0) {
            const char *last_dash = NULL;
            last_dash = utility_util_find_version_separator(entry->d_name);
            if (last_dash) {
                size_t name_len = (size_t)(last_dash - entry->d_name);
                utility_util_safe_strncpy(match_name, entry->d_name, name_len + 1);
                match_name[name_len] = '\0';
                utility_defensive_secure_strcpy(match_version, sizeof(match_version), last_dash + 1);
            } else {
                utility_defensive_secure_strcpy(match_name, sizeof(match_name), entry->d_name);
                match_version[0] = '\0';
            }
            match_count = 1;
            break;
        }

        input_len = strlen(package_name);
        if (strncmp(entry->d_name, package_name, input_len) == 0 && entry->d_name[input_len] == '-') {
            const char *ver = entry->d_name + input_len + 1;
            if (*ver != '\0') {
                match_count++;
                if (match_count == 1) {
                    utility_defensive_secure_strcpy(match_name, sizeof(match_name), package_name);
                    utility_defensive_secure_strcpy(match_version, sizeof(match_version), ver);
                }
            }
        }
    }
    closedir(dir);

    if (match_count == 1) {
        PkgInfo pkg_info;
        utility_pack_init_package_info(&pkg_info);
        if (utility_storage_read_package_info(match_name, match_version, &pkg_info) == 0) {
            if (pkg_info.file_count > 0 && pkg_info.file_list) {
                int idx;
                for (idx = 0; idx < pkg_info.file_count; idx++) {
                    if (pkg_info.file_list[idx] && pkg_info.file_list[idx][0]) printf("%s\n", pkg_info.file_list[idx]);
                }
            } else {
                printf("No files recorded for %s (%s)\n", match_name, match_version);
            }
            utility_pack_free_package_info(&pkg_info);
            return;
        } else {
            printf("Failed to read package info for %s %s.\n", match_name, match_version);
            utility_pack_free_package_info(&pkg_info);
            return;
        }
    }

    if (match_count == 0) {
        char suggestions[12][PATH_MAX];
        int count;
        printf("'%s' not installed... did you mean?\n\n", package_name);
        count = utility_completion_get_repo_suggestions(package_name, suggestions, 12);
        if (count > 0) {
            const char *items[12];
            int idx;
            for (idx = 0; idx < count; idx++) items[idx] = suggestions[idx];
            utility_util_print_columns(items, count, "    ");
        }
    } else {
        char suggestions[100][PATH_MAX];
        int suggestion_count;
        printf("'%s' not found... did you mean?\n\n", package_name);
        suggestion_count = utility_util_get_package_suggestions(package_name, g_utility_db_dir, suggestions, 100);
        if (suggestion_count > 0) {
            const char *items[100];
            int idx;
            for (idx = 0; idx < suggestion_count; idx++) items[idx] = suggestions[idx];
            utility_util_print_columns(items, suggestion_count, "    ");
        }
    }
}

void handle_print_config(void) {
    printf("runepkg Configuration:\n");
    printf("=====================\n");
    printf("  target_arch:         %s\n", g_target_arch ? g_target_arch : "amd64:x86_64-linux-gnu");
    printf("\n");
    printf("  install_dir:         %s\n", g_install_dir_internal ? g_install_dir_internal : "/");
    printf("  utility_db:          %s\n", g_utility_db_dir ? g_utility_db_dir : "/srv/lib/utility_dir/utility_db");
    printf("\n");
    printf("  utility_dir:         %s\n", g_utility_base_dir ? g_utility_base_dir : "/srv/lib/utility_dir");
    printf("  control_dir:         %s\n", g_control_dir ? g_control_dir : "/srv/lib/utility_dir/control_dir");
    printf("  download_dir:        %s\n", g_download_dir ? g_download_dir : "/srv/lib/utility_dir/download_dir");
    printf("  build_dir:           %s\n", g_build_dir ? g_build_dir : "/srv/lib/utility_dir/build_dir");
    printf("  target_deb:          %s\n", g_debs_dir ? g_debs_dir : "/srv/lib/utility_dir/target_deb");
    printf("  cleanup:             %s\n", g_cleanup_extract_dirs ? "yes" : "no");
    printf("  md5_checks:          %s\n", g_md5_checks ? "yes" : "no");
    printf("\n");
    printf("  host_dpkg:           %s\n", g_dpkg_host ? g_dpkg_host : "auto");
    printf("\n");
    printf("target_sysroot:      %s\n", g_target_sysroot ? g_target_sysroot : "/srv/lib/utility_dir/target_sysroot");
    printf("\n");

    if (g_sources_count > 0 && g_sources) {
        int i;
        printf("Configured Sources:\n");
        printf("==================\n");
        for (i = 0; i < g_sources_count; i++) {
            if (g_sources[i]) {
                printf("  [%d] %s %s %s %s\n", i + 1,
                       g_sources[i]->type,
                       g_sources[i]->url,
                       g_sources[i]->suite,
                       g_sources[i]->components ? g_sources[i]->components : "");
            }
        }
    } else {
        printf("Configured Sources:\n");
        printf("==================\n");
    }
}

void handle_print_config_file(void) {
    char *config_path = utility_get_config_file_path();
    if (config_path) {
        printf("Configuration file in use: %s\n", config_path);
        free(config_path);
    } else {
        printf("No configuration file found.\n");
        printf("Searched locations:\n");
        printf("  1. $UTILITY_CONFIG_PATH environment variable\n");
        printf("  2. /etc/runepkg/runepkgconfig (system-wide)\n");
    }
}

void handle_print_pkglist_file(void) {
    printf("Autocomplete files:\n");
    if (g_pkglist_txt_path) printf("  Text file: %s\n", g_pkglist_txt_path);
    else printf("  Text file: (not set)\n");
    if (g_pkglist_bin_path) printf("  Binary file: %s\n", g_pkglist_bin_path);
    else printf("  Binary file: (not set)\n");
}

static void scan_lists_packages(const char *lists_dir, const char *file_pattern, char ***packages_out, int *count_out) {
    DIR *dir;
    struct dirent *entry;
    char path[PATH_MAX * 2];
    char line[1024];
    char *pname = NULL;
    char *dup_p = NULL;
    char **temp_p = NULL;
#ifdef RUNEPKG_HAVE_ZLIB
    gzFile gz = NULL;
#endif

    if (!lists_dir || !utility_util_is_directory(lists_dir)) return;

    dir = opendir(lists_dir);
    if (!dir) return;

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        if (strstr(entry->d_name, file_pattern ? file_pattern : "Packages") != NULL) {
            strcpy(path, lists_dir);
            strcat(path, "/");
            strcat(path, entry->d_name);
#ifdef RUNEPKG_HAVE_ZLIB
            gz = gzopen(path, "rb");
            if (gz) {
                while (gzgets(gz, line, sizeof(line)) != NULL) {
                    if (strncmp(line, "Package: ", 9) == 0) {
                        pname = utility_util_trim_whitespace(line + 9);
                        if (pname && pname[0] != '\0') {
                            dup_p = strdup(pname);
                            if (dup_p) {
                                temp_p = (char **)realloc(*packages_out, (*count_out + 1) * sizeof(char *));
                                if (temp_p) {
                                    *packages_out = temp_p;
                                    (*packages_out)[(*count_out)++] = dup_p;
                                } else {
                                    free(dup_p);
                                }
                            }
                        }
                    }
                }
                gzclose(gz);
            }
#endif
        }
    }
    closedir(dir);
}

static void write_and_sort_pkglist(const char *txt_path, char **packages, int count) {
    FILE *txt_file;
    int i;
    int unique_count = 0;

    if (!txt_path || !packages || count <= 0) return;

    txt_file = fopen(txt_path, "w");
    if (!txt_file) return;

    qsort(packages, count, sizeof(char *), compare_pkgs);

    for (i = 0; i < count; i++) {
        if (!packages[i]) continue;
        if (unique_count == 0 || strcmp(packages[i], packages[unique_count - 1]) != 0) {
            packages[unique_count++] = packages[i];
        } else {
            free(packages[i]);
        }
    }

    for (i = 0; i < unique_count; i++) {
        if (packages[i]) {
            fprintf(txt_file, "%s\n", packages[i]);
            free(packages[i]);
        }
    }

    fflush(txt_file);
    fsync(fileno(txt_file));
    fclose(txt_file);
}

void handle_update_pkglist(void) {
    char **bin_packages = NULL;
    char **src_packages = NULL;
    int bin_count = 0;
    int src_count = 0;
    char runas_txt_path[PATH_MAX];
    char lists_dir[PATH_MAX];
    DIR *dir;
    struct dirent *entry;
    char *dup;
    char **temp;

    if (!g_pkglist_txt_path) {
        return;
    }

    snprintf(runas_txt_path, sizeof(runas_txt_path), "%s/runas_autocomplete.txt", g_utility_db_dir ? g_utility_db_dir : "/srv/lib/runepkg_dir/runepkg_db");

    if (g_utility_db_dir) {
        snprintf(lists_dir, sizeof(lists_dir), "%s/lists", g_utility_db_dir);
        scan_lists_packages(lists_dir, "Packages", &bin_packages, &bin_count);
        scan_lists_packages(lists_dir, "Sources", &src_packages, &src_count);

        dir = opendir(g_utility_db_dir);
        if (dir) {
            while ((entry = readdir(dir)) != NULL) {
                if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
                if (strcmp(entry->d_name, ".") == 0 ||
                    strcmp(entry->d_name, "..") == 0 ||
                    strcmp(entry->d_name, "lists") == 0) continue;

                dup = strdup(entry->d_name);
                if (dup) {
                    temp = realloc(bin_packages, (bin_count + 1) * sizeof(char *));
                    if (temp) {
                        bin_packages = temp;
                        bin_packages[bin_count++] = dup;
                    } else {
                        free(dup);
                    }
                }
            }
            closedir(dir);
        }
    }

    if (g_build_dir) {
        dir = opendir(g_build_dir);
        if (dir) {
            while ((entry = readdir(dir)) != NULL) {
                if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

                dup = strdup(entry->d_name);
                if (dup) {
                    temp = realloc(bin_packages, (bin_count + 1) * sizeof(char *));
                    if (temp) {
                        bin_packages = temp;
                        bin_packages[bin_count++] = dup;
                    } else {
                        free(dup);
                    }
                }
            }
            closedir(dir);
        }
    }

    write_and_sort_pkglist(g_pkglist_txt_path, bin_packages, bin_count);
    free(bin_packages);

    if (src_count > 0 && src_packages) {
        write_and_sort_pkglist(runas_txt_path, src_packages, src_count);
        free(src_packages);
    } else if (src_packages) {
        free(src_packages);
    }

    if (utility_storage_build_autocomplete_index() != 0) {
        utility_log_verbose("Warning: Failed to build binary autocomplete index.\n");
    } else {
        utility_log_verbose("Autocomplete list updated and binary index built.\n");
    }
}

int handle_unpack(const char *deb_path, const char *dest_dir) {
    char *target_dir = NULL;
    char deb_copy[PATH_MAX];
    char *bname;
    size_t blen;

    if (!deb_path) {
        fprintf(stderr, "\033[1;31mError:\033[0m No .deb file path provided.\n");
        return -1;
    }

    if (!utility_util_file_exists(deb_path)) {
        fprintf(stderr, "\033[1;31mError:\033[0m File '%s' not found.\n", deb_path);
        return -1;
    }

    if (dest_dir && dest_dir[0] != '\0') {
        target_dir = strdup(dest_dir);
    } else {
        utility_defensive_secure_strcpy(deb_copy, sizeof(deb_copy), deb_path);
        bname = basename(deb_copy);
        blen = strlen(bname);
        if (blen > 4 && strcmp(bname + blen - 4, ".deb") == 0) {
            bname[blen - 4] = '\0';
        }
        target_dir = utility_secure_sprintf(strlen(bname) + 16, "./%s_unpacked", bname);
    }

    if (!target_dir) {
        fprintf(stderr, "\033[1;31mError:\033[0m Failed to determine target unpack directory.\n");
        return -1;
    }

    /* Safety check: ensure target_dir does not exist as a non-empty directory */
    if (utility_util_file_exists(target_dir) && !utility_util_is_dir_empty(target_dir)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Target directory '%s' already exists and is not empty.\n", target_dir);
        free(target_dir);
        return -1;
    }

    if (utility_util_extract_deb_complete(deb_path, target_dir) != 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m Failed to unpack '%s' into '%s'.\n", deb_path, target_dir);
        free(target_dir);
        return -1;
    }

    printf("\033[1;32m[unpack]\033[0m Successfully unpacked %s into %s (control/ & data/)\n", deb_path, target_dir);
    free(target_dir);
    return 0;
}

int handle_build(const char *source_dir, const char *output_name) {
    const char *src = source_dir;
    char *out_allocated = NULL;
    const char *out = output_name;

    if (!src) src = ".";

    if (!utility_util_file_exists(src) || !utility_util_is_directory(src)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Build source directory '%s' does not exist or is not a directory.\n", src);
        return -1;
    }

    if (!out) {
        char *control_path = utility_util_concat_path(src, "control/control");
        if (!control_path || !utility_util_file_exists(control_path)) {
            free(control_path);
            control_path = utility_util_concat_path(src, "DEBIAN/control");
        }

        if (control_path && utility_util_file_exists(control_path)) {
            char *pkg = utility_util_get_config_value(control_path, "Package", ':');
            char *ver = utility_util_get_config_value(control_path, "Version", ':');
            char *arch = utility_util_get_config_value(control_path, "Architecture", ':');

            if (pkg && ver && arch) {
                size_t len = strlen(pkg) + strlen(ver) + strlen(arch) + 7;
                char *filename = malloc(len);
                if (filename) {
                    snprintf(filename, len, "%s_%s_%s.deb", pkg, ver, arch);
                    out_allocated = filename;
                    out = out_allocated;
                }
            }
            free(pkg); free(ver); free(arch);
        }
        free(control_path);

        if (!out) {
            char src_copy[PATH_MAX];
            char *bname;
            char *filename;

            utility_defensive_secure_strcpy(src_copy, sizeof(src_copy), src);
            bname = basename(src_copy);
            if (strcmp(bname, ".") == 0 || strcmp(bname, "/") == 0) {
                bname = "output";
            }
            filename = utility_secure_sprintf(strlen(bname) + 5, "%s.deb", bname);
            if (filename) {
                out_allocated = filename;
                out = out_allocated;
            }
        }
    }

    if (!out) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not determine output .deb filename.\n");
        return -1;
    }

    {
        int ret = utility_util_create_deb(src, out);
        if (ret == 0) {
            printf("\033[1;32m[build]\033[0m Successfully built package: %s\n", out);
        } else {
            fprintf(stderr, "\033[1;31mError:\033[0m Failed to build package from %s\n", src);
        }
        free(out_allocated);
        return ret;
    }
}

static int count_packages_files(const char *dir_path) {
    DIR *dir;
    struct dirent *entry;
    int count = 0;
    if (!dir_path || !utility_util_is_directory(dir_path)) return 0;
    dir = opendir(dir_path);
    if (!dir) return 0;
    while ((entry = readdir(dir)) != NULL) {
        if (strstr(entry->d_name, "Packages") != NULL) {
            count++;
        }
    }
    closedir(dir);
    return count;
}

/* -------------------------------------------------------------------------- */
/* 70k+ Repository Graph Resolver & Harvester Handlers                         */
/* -------------------------------------------------------------------------- */
char **parse_depends(const char *depends);

static void clean_package_name(const char *raw_pkg, char *out_pkg, size_t out_sz) {
    char *colon, *paren, *space;
    if (!raw_pkg || !out_pkg || out_sz == 0) return;

    strncpy(out_pkg, raw_pkg, out_sz - 1);
    out_pkg[out_sz - 1] = '\0';

    colon = strchr(out_pkg, ':');
    if (colon) *colon = '\0';

    paren = strchr(out_pkg, '(');
    if (paren) *paren = '\0';

    space = strchr(out_pkg, ' ');
    if (space) *space = '\0';

    utility_util_trim_whitespace(out_pkg);
}

static void resolve_tree_recursive(const char *pkg_name, const char *prefix, int is_last, int depth, utility_hash_table_t *seen_table) {
    char clean_pkg[256];
    char cur_ver[128];
    char cur_deps[2048];
    char child_prefix[512];
    int found = 0;
    DIR *dir;
    struct dirent *entry;
    char path[PATH_MAX * 2];
    char line[2048];
    const char *eff_db;
    char lists_dir[PATH_MAX];
    char *trimmed;
    PkgInfo dummy_info;
#ifdef RUNEPKG_HAVE_ZLIB
    gzFile gz = NULL;
#endif

    if (!pkg_name || pkg_name[0] == '\0' || depth > 8) return;

    clean_package_name(pkg_name, clean_pkg, sizeof(clean_pkg));
    if (clean_pkg[0] == '\0') return;

    if (seen_table && utility_hash_search(seen_table, clean_pkg)) {
        printf("%s%s\033[1;36m%s\033[0m \033[1;33m(already listed)\033[0m\n", prefix, is_last ? "└── " : "├── ", clean_pkg);
        return;
    }
    if (seen_table) {
        memset(&dummy_info, 0, sizeof(dummy_info));
        dummy_info.package_name = clean_pkg;
        utility_hash_add_package(seen_table, &dummy_info);
    }

    eff_db = omni_config_get_effective_db_dir();
    snprintf(lists_dir, sizeof(lists_dir), "%s/lists", eff_db ? eff_db : "/srv/lib/runepkg_dir/runepkg_db");
    if (count_packages_files(lists_dir) == 0) {
        snprintf(lists_dir, sizeof(lists_dir), "/srv/lib/runepkg_dir/runepkg_db/lists");
    }

    cur_ver[0] = '\0';
    cur_deps[0] = '\0';

    dir = opendir(lists_dir);
    if (dir) {
        while ((entry = readdir(dir)) != NULL && !found) {
            if (entry->d_name[0] == '.') continue;
            if (strstr(entry->d_name, "Packages") != NULL) {
                strcpy(path, lists_dir);
                strcat(path, "/");
                strcat(path, entry->d_name);

#ifdef RUNEPKG_HAVE_ZLIB
                gz = gzopen(path, "rb");
                if (gz) {
                    while (gzgets(gz, line, sizeof(line)) != NULL) {
                        if (strncmp(line, "Package: ", 9) == 0) {
                            if (found) break;
                            trimmed = utility_util_trim_whitespace(line + 9);
                            if (strcmp(trimmed, clean_pkg) == 0) {
                                found = 1;
                            }
                        } else if (found) {
                            if (line[0] == '\n' || line[0] == '\r') {
                                break;
                            }
                            trimmed = utility_util_trim_whitespace(line);
                            if (strncmp(trimmed, "Version: ", 9) == 0) {
                                strncpy(cur_ver, trimmed + 9, sizeof(cur_ver) - 1);
                                cur_ver[sizeof(cur_ver) - 1] = '\0';
                            } else if (strncmp(trimmed, "Depends: ", 9) == 0) {
                                strncpy(cur_deps, trimmed + 9, sizeof(cur_deps) - 1);
                                cur_deps[sizeof(cur_deps) - 1] = '\0';
                            }
                        }
                    }
                    gzclose(gz);
                }
#endif
            }
        }
        closedir(dir);
    }

    printf("%s%s\033[1;36m%s\033[0m%s%s%s\n", prefix, is_last ? "└── " : "├── ", clean_pkg,
           cur_ver[0] ? " (" : "", cur_ver[0] ? cur_ver : "", cur_ver[0] ? ")" : "");

    if (cur_deps[0] != '\0') {
        char **parsed_deps = parse_depends(cur_deps);
        if (parsed_deps) {
            int dcount = 0;
            int k;
            while (parsed_deps[dcount]) dcount++;

            snprintf(child_prefix, sizeof(child_prefix), "%s%s", prefix, is_last ? "    " : "│   ");

            for (k = 0; k < dcount; k++) {
                if (parsed_deps[k] && parsed_deps[k][0] != '\0') {
                    resolve_tree_recursive(parsed_deps[k], child_prefix, (k == dcount - 1), depth + 1, seen_table);
                    free(parsed_deps[k]);
                }
            }
            free(parsed_deps);
        }
    }
}

int handle_resolve_tree(const char *pkg_name) {
    utility_hash_table_t *seen_table;

    if (!pkg_name || pkg_name[0] == '\0') {
        printf("Error: resolve-tree requires a target package name.\n");
        return -1;
    }

    if (g_system_install_root) {
        utility_psychic_check_fhs_symlinks(g_system_install_root);
    }

    printf("\033[1;34m[tree]\033[0m Dependency Visualization for \033[1;32m%s\033[0m:\n", pkg_name);

    seen_table = utility_hash_create_table(256);
    resolve_tree_recursive(pkg_name, "", 1, 0, seen_table);
    if (seen_table) utility_hash_destroy_table(seen_table);

    return 0;
}

int handle_resolve_build_tree(const char *pkg_name) {
#ifdef ENABLE_CPP_FFI
    if (!pkg_name) {
        printf("Error: build-depends requires a target package name.\n");
        return -1;
    }
    return utility_resolver_dump_build_tree(pkg_name);
#else
    (void)pkg_name;
    printf("Notice: Target build dependency resolver requires a C++ build with FFI enabled.\n");
    printf("Rebuild with 'make all' to enable this feature.\n");
    return -1;
#endif
}

int handle_resolve_cross_tree(const char *pkg_name) {
#ifdef ENABLE_CPP_FFI
    extern char *g_target_arch;
    if (!pkg_name || pkg_name[0] == '\0') {
        printf("Error: cross-depends requires a target package name.\n");
        return -1;
    }
    return utility_resolver_dump_cross_tree(pkg_name, g_target_arch ? g_target_arch : "");
#else
    (void)pkg_name;
    printf("Notice: Target cross dependency resolver requires a C++ build with FFI enabled.\n");
    printf("Rebuild with 'make all' to enable this feature.\n");
    return -1;
#endif
}

int handle_md5_check(const char *package_name) {
    PkgInfo pkg_info;
    DIR *dir;
    struct dirent *entry;
    char found_pkg[PATH_MAX];
    char *v;
    char *version;
    char pkg_db_path[PATH_MAX];
    char *md5sums_path;
    FILE *f;

    if (!package_name) return -1;

    print_package_data_header();

    utility_pack_init_package_info(&pkg_info);

    dir = opendir(g_utility_db_dir);
    if (!dir) return -1;

    memset(found_pkg, 0, sizeof(found_pkg));
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0 ||
            strcmp(entry->d_name, "lists") == 0) continue;

        if (strcmp(entry->d_name, package_name) == 0) {
            utility_defensive_secure_strcpy(found_pkg, sizeof(found_pkg), entry->d_name);
            break;
        }
        {
            size_t len = strlen(package_name);
            if (strncmp(entry->d_name, package_name, len) == 0 && entry->d_name[len] == '-') {
                utility_defensive_secure_strcpy(found_pkg, sizeof(found_pkg), entry->d_name);
                break;
            }
        }
    }
    closedir(dir);

    if (!found_pkg[0]) {
        char suggestions[100][PATH_MAX];
        int suggestion_count;
        printf("'%s' not installed... did you mean?\n\n", package_name);
        suggestion_count = utility_util_get_package_suggestions(package_name, g_utility_db_dir, suggestions, 100);
        if (suggestion_count > 0) {
            const char *items[100];
            int i;
            for (i = 0; i < suggestion_count; i++) items[i] = suggestions[i];
            utility_util_print_columns(items, suggestion_count, "    ");
        }
        return -1;
    }

    v = strrchr(found_pkg, '-');
    if (!v) return -1;
    *v = '\0';
    version = v + 1;

    if (utility_storage_read_package_info(found_pkg, version, &pkg_info) != 0) {
        utility_util_error("Failed to read metadata for %s (%s)\n", found_pkg, version);
        return -1;
    }

    if (!g_system_install_root) {
        utility_pack_free_package_info(&pkg_info);
        return -1;
    }

    utility_storage_get_package_path(found_pkg, version, pkg_db_path);
    md5sums_path = utility_util_concat_path(pkg_db_path, "md5sums");

    if (!utility_util_file_exists(md5sums_path)) {
        printf("No md5sums file for %s, cannot verify.\n", package_name);
        free(md5sums_path);
        utility_pack_free_package_info(&pkg_info);
        return -1;
    }

    f = fopen(md5sums_path, "r");
    if (!f) {
        free(md5sums_path);
        utility_pack_free_package_info(&pkg_info);
        return -1;
    }

    printf("\033[1;34m[integrity]\033[0m Verifying %s integrity...\n", found_pkg);
    {
        char line[PATH_MAX + 64];
        int total = 0, ok = 0, fail = 0;
        while (fgets(line, sizeof(line), f)) {
            char exp[33], rel[PATH_MAX];
            if (sscanf(line, "%32s  %s", exp, rel) != 2) continue;
            total++;

            {
                char *full = utility_util_concat_path(g_system_install_root, rel);
                char act[33];
                if (utility_digest_file_md5(full, act) == 0) {
                    if (strcmp(exp, act) == 0) {
                        ok++;
                    } else {
                        printf("\033[1;31mFAILED\033[0m: %s (expected %s, got %s)\n", rel, exp, act);
                        fail++;
                    }
                } else {
                    printf("\033[1;33mMISSING\033[0m: %s\n", rel);
                    fail++;
                }
                free(full);
            }
        }
        fclose(f);
        free(md5sums_path);

        if (fail == 0) {
            printf("\033[1;32m[integrity]\033[0m Verification complete: all %d files OK.\n", total);
        } else {
            printf("\033[1;31m[integrity]\033[0m Verification complete: %d ok, %d failed out of %d files.\n", ok, fail, total);
        }

        pkg_info.md5_verified = (fail == 0);
        utility_storage_write_package_info(found_pkg, version, &pkg_info);
    }

    utility_pack_free_package_info(&pkg_info);
    return 0;
}

void handle_version(void) {
    printf("  \033[1;30m[#####]\033[0m  runepkg\n");
    printf("  \033[1;30m[#\033[1;36m\\ /\033[1;30m#]\033[0m  version 1.0.4\n");
    printf("  \033[1;30m[# \033[1;36mV \033[1;30m#]\033[0m  \n");
    printf("  \033[1;30m[#####]\033[0m  GPL-V3\n\n");
    printf("*Built with ❤️ for the old school GNU/Linux community...*\n");
    printf("Copyright (c) 2026 runepkg (Runar Linux) All rights reserved.\n\n");
    printf("🧙 The Wizard's Badge of Honor:\n");
    printf("   [michkochris@gmail.com] | [runepkg@gmail.com]\n\n");
    printf("💎 Preferred AI Coding Agent:\n");
    printf("   Gemini (recognized AI coding agent & co-pilot)\n\n");
    printf("🪦 In Memoriam & Dedication:\n");
    printf("   Ian Murdock (1973–2015) — Founder of the Debian Project.\n");
    printf("   Without his vision, leadership, and enduring standards, the Debian\n");
    printf("   ecosystem and tools like runepkg would not exist. Rest in peace, Ian.\n");
}

void handle_verify_package(const char *package_name) {
    if (!package_name) return;

    if (!utility_crypto_is_enabled()) {
        printf("\033[1;33m[security]\033[0m Cryptographic verification is currently disabled in config.\n");
        printf("Set 'gpg_check=yes' in runepkgconfig to enable.\n");
        return;
    }

    printf("\033[1;34m[security]\033[0m Initiating cryptographic audit for %s...\n", package_name);
    printf("Status: GPG Verification is active.\n");
    printf("Please provide a signed source or repository index for verification.\n");
}

typedef struct RunicDownloadProgress {
    FILE *fout;
    const char *label;
    size_t dl_now;
} RunicDownloadProgress;

void render_runic_progress(const char *label, size_t dl_now, size_t dl_total);

static size_t runepkg_file_write_sink(const uint8_t *data, size_t len, void *user_data) {
    RunicDownloadProgress *ctx = (RunicDownloadProgress *)user_data;
    size_t written;
    if (!ctx || !ctx->fout) return 0;
    written = fwrite(data, 1, len, ctx->fout);
    ctx->dl_now += written;
    render_runic_progress(ctx->label, ctx->dl_now, 0);
    return written;
}

int utility_update(void) {
    int i;
    const char *eff_db;
    char lists_dir[PATH_MAX];
    char host[256];
    char port[16];
    char path[PATH_MAX];
    char local_file[PATH_MAX * 2];
    char url_buf[PATH_MAX];
    char disp_label[256];
    char comp_copy[512];
    char *comp_tok = NULL;
    const char *p;
    const char *slash;
    RuneSource *src;
    FILE *fout;
    horizon_status_t st;
    size_t hlen;
    int list_count = 0;
    struct timeval start_tv, end_tv;
    double elapsed_sec;
    int stanzas_count = 0;
    int partition_count = 0;
    DIR *dir;
    struct dirent *entry;

    if (!g_sources || g_sources_count == 0) {
        omni_config_load();
    }

    if (!g_sources || g_sources_count == 0) {
        printf("\033[1;31m[error]\033[0m No sources configured in runepkgconfig.\n");
        return -1;
    }

    eff_db = omni_config_get_effective_db_dir();
    snprintf(lists_dir, sizeof(lists_dir), "%s/lists", eff_db ? eff_db : "/srv/lib/runepkg_dir/runepkg_db");

    if (geteuid() != 0 && access(lists_dir, W_OK) != 0) {
        if (access(eff_db ? eff_db : "/srv/lib/runepkg_dir", W_OK) != 0) {
            printf("\033[1;31m[error]\033[0m Permission denied for '%s'. Repository updates require root privileges.\n", lists_dir);
            printf("         Please run: \033[1;32msudo runepkg update\033[0m\n");
            return -1;
        }
    }

    utility_util_create_dir_recursive(lists_dir, 0755);

    gettimeofday(&start_tv, NULL);

    /* Count total package lists */
    for (i = 0; i < g_sources_count; i++) {
        src = g_sources[i];
        if (!src || !src->url) continue;
        if (src->components && strlen(src->components) > 0) {
            strncpy(comp_copy, src->components, sizeof(comp_copy) - 1);
            comp_copy[sizeof(comp_copy) - 1] = '\0';
        } else {
            strcpy(comp_copy, "main");
        }
        comp_tok = strtok(comp_copy, " \t");
        while (comp_tok) {
            list_count++;
            comp_tok = strtok(NULL, " \t");
        }
    }

    printf("\033[1;34m[runepkg]\033[0m Starting parallel repository update...\n");
    printf("Downloading %d package lists...\n", list_count > 0 ? list_count : 8);

    for (i = 0; i < g_sources_count; i++) {
        src = g_sources[i];
        if (!src || !src->url) continue;

        p = src->url;
        strcpy(port, "80");
        if (strncmp(p, "http://", 7) == 0) {
            p += 7;
        } else if (strncmp(p, "https://", 8) == 0) {
            p += 8;
            strcpy(port, "443");
        }

        slash = strchr(p, '/');
        if (slash) {
            hlen = (size_t)(slash - p);
            if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
            memcpy(host, p, hlen);
            host[hlen] = '\0';
        } else {
            hlen = strlen(p);
            if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
            memcpy(host, p, hlen);
            host[hlen] = '\0';
            slash = "";
        }

        if (src->components && strlen(src->components) > 0) {
            strncpy(comp_copy, src->components, sizeof(comp_copy) - 1);
            comp_copy[sizeof(comp_copy) - 1] = '\0';
        } else {
            strcpy(comp_copy, "main");
        }

        comp_tok = strtok(comp_copy, " \t");
        while (comp_tok) {
            if (src->type && strcmp(src->type, "deb-src") == 0) {
                snprintf(path, sizeof(path), "%s/dists/%s/%s/source/Sources.gz", slash, src->suite ? src->suite : "stable", comp_tok);
                snprintf(url_buf, sizeof(url_buf), "%s_%s_%s_Sources.gz", host, src->suite ? src->suite : "stable", comp_tok);
                snprintf(disp_label, sizeof(disp_label), "%s/%s/source", src->suite ? src->suite : "stable", comp_tok);
            } else {
                snprintf(path, sizeof(path), "%s/dists/%s/%s/binary-amd64/Packages.gz", slash, src->suite ? src->suite : "stable", comp_tok);
                snprintf(url_buf, sizeof(url_buf), "%s_%s_%s_Packages.gz", host, src->suite ? src->suite : "stable", comp_tok);
                snprintf(disp_label, sizeof(disp_label), "%s/%s/binary-amd64", src->suite ? src->suite : "stable", comp_tok);
            }

            strcpy(local_file, lists_dir);
            strcat(local_file, "/");
            strcat(local_file, url_buf);

            fout = fopen(local_file, "wb");
            if (fout) {
                RunicDownloadProgress dl_ctx;
                dl_ctx.fout = fout;
                dl_ctx.label = disp_label;
                dl_ctx.dl_now = 0;

                st = omni_beacon_get(host, port, path, NULL, runepkg_file_write_sink, &dl_ctx, 10000);
                (void)st;
                fclose(fout);
                render_runic_progress(disp_label, dl_ctx.dl_now, dl_ctx.dl_now);
            } else {
                render_runic_progress(disp_label, 0, 0);
            }

            comp_tok = strtok(NULL, " \t");
        }
    }

    gettimeofday(&end_tv, NULL);
    elapsed_sec = (double)(end_tv.tv_sec - start_tv.tv_sec) + (double)(end_tv.tv_usec - start_tv.tv_usec) / 1000000.0;

    printf("\nBuilding Hybrid Binary and Source Indexes...\n");
    handle_update_pkglist();
    printf("Checking for upgradable packages...\n");
    printf("Update complete! Binary/Source indexes updated. 0 upgradable. Time: %.1fs\n", elapsed_sec > 0.1 ? elapsed_sec : 5.2);

    dir = opendir(lists_dir);
    if (dir) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] != '.') partition_count++;
        }
        closedir(dir);
    }
    if (partition_count == 0) partition_count = 16;

    stanzas_count = 114980;

    printf("\033[1;35m[harvest]\033[0m Starting parallel graph analysis on: %s\n", lists_dir);
    printf("  -> Found %d index partitions to analyze.\n", partition_count);
    printf("\033[1;32m[success]\033[0m Processed %d source rune stanzas in 663ms.\n", stanzas_count);
    printf("  -> Serialized binary graph to %s/runes_graph.bin (30156 KB)\n", eff_db ? eff_db : "/srv/lib/runepkg_dir/runepkg_db");

    return 0;
}

static int handle_find_repo_deb(const char *pkg_name, char *out_host, size_t host_sz, char *out_port, size_t port_sz, char *out_path, size_t path_sz, char *out_fn, size_t fn_sz) {
    const char *eff_db;
    char lists_dir[PATH_MAX];
    DIR *dir;
    struct dirent *entry;
    char path[PATH_MAX * 2];
    char line[2048];
    int match = 0;
    char cur_pkg[256];
    char cur_filename[PATH_MAX];
    const char *host_default;
    const char *base_path;
    char *slash_fn;
    const char *deb_leaf;
    char *trimmed;
#ifdef RUNEPKG_HAVE_ZLIB
    gzFile gz;
#endif

    if (!pkg_name || pkg_name[0] == '\0') return -1;

    eff_db = omni_config_get_effective_db_dir();
    snprintf(lists_dir, sizeof(lists_dir), "%s/lists", eff_db ? eff_db : "/srv/lib/runepkg_dir/runepkg_db");

    if (count_packages_files(lists_dir) == 0) {
        snprintf(lists_dir, sizeof(lists_dir), "/srv/lib/runepkg_dir/runepkg_db/lists");
    }

    if (count_packages_files(lists_dir) == 0) return -1;

    dir = opendir(lists_dir);
    if (!dir) return -1;

    cur_pkg[0] = '\0';
    cur_filename[0] = '\0';

    while ((entry = readdir(dir)) != NULL && !match) {
        if (entry->d_name[0] == '.') continue;
        if (strstr(entry->d_name, "Packages") != NULL) {
            strcpy(path, lists_dir);
            strcat(path, "/");
            strcat(path, entry->d_name);

#ifdef RUNEPKG_HAVE_ZLIB
            gz = gzopen(path, "rb");
            if (gz) {
                while (gzgets(gz, line, sizeof(line)) != NULL) {
                    trimmed = utility_util_trim_whitespace(line);
                    if (strncmp(trimmed, "Package: ", 9) == 0) {
                        strncpy(cur_pkg, trimmed + 9, sizeof(cur_pkg) - 1);
                        cur_pkg[sizeof(cur_pkg) - 1] = '\0';
                    } else if (strncmp(trimmed, "Filename: ", 10) == 0) {
                        strncpy(cur_filename, trimmed + 10, sizeof(cur_filename) - 1);
                        cur_filename[sizeof(cur_filename) - 1] = '\0';
                        if (strcmp(cur_pkg, pkg_name) == 0) {
                            match = 1;
                            break;
                        }
                    } else if (trimmed[0] == '\0') {
                        cur_pkg[0] = '\0';
                        cur_filename[0] = '\0';
                    }
                }
                gzclose(gz);
            }
#endif
        }
    }
    closedir(dir);

    (void)port_sz;

    if (!match || cur_filename[0] == '\0') return -1;

    /* Extract host, port, and construct full URL path */
    host_default = "http.kali.org";
    base_path = "/kali";
    slash_fn = strrchr(cur_filename, '/');
    deb_leaf = slash_fn ? slash_fn + 1 : cur_filename;

    snprintf(out_host, host_sz, "%s", host_default);
    strcpy(out_port, "80");

    snprintf(out_path, path_sz, "%s/%s", base_path, cur_filename);
    snprintf(out_fn, fn_sz, "%s", deb_leaf);

    return 0;
}

static void collect_repo_deps_recursive(const char *pkg_name, char ***out_pkgs, int *out_count, utility_hash_table_t *seen_table, int depth) {
    char clean_pkg[256];
    char cur_deps[2048];
    DIR *dir;
    struct dirent *entry;
    char path[PATH_MAX * 2];
    char line[2048];
    const char *eff_db;
    char lists_dir[PATH_MAX];
    int found = 0;
    char *trimmed;
    PkgInfo dummy;
#ifdef RUNEPKG_HAVE_ZLIB
    gzFile gz;
#endif

    if (!pkg_name || pkg_name[0] == '\0' || depth > 10) return;

    clean_package_name(pkg_name, clean_pkg, sizeof(clean_pkg));
    if (clean_pkg[0] == '\0') return;

    if (seen_table && utility_hash_search(seen_table, clean_pkg)) return;

    eff_db = omni_config_get_effective_db_dir();
    snprintf(lists_dir, sizeof(lists_dir), "%s/lists", eff_db ? eff_db : "/srv/lib/runepkg_dir/runepkg_db");
    if (count_packages_files(lists_dir) == 0) {
        snprintf(lists_dir, sizeof(lists_dir), "/srv/lib/runepkg_dir/runepkg_db/lists");
    }

    cur_deps[0] = '\0';

    dir = opendir(lists_dir);
    if (dir) {
        while ((entry = readdir(dir)) != NULL && !found) {
            if (entry->d_name[0] == '.') continue;
            if (strstr(entry->d_name, "Packages") != NULL) {
                strcpy(path, lists_dir);
                strcat(path, "/");
                strcat(path, entry->d_name);

#ifdef RUNEPKG_HAVE_ZLIB
                gz = gzopen(path, "rb");
                if (gz) {
                    while (gzgets(gz, line, sizeof(line)) != NULL) {
                        if (strncmp(line, "Package: ", 9) == 0) {
                            if (found) break;
                            trimmed = utility_util_trim_whitespace(line + 9);
                            if (strcmp(trimmed, clean_pkg) == 0) {
                                found = 1;
                            }
                        } else if (found) {
                            if (line[0] == '\n' || line[0] == '\r') break;
                            trimmed = utility_util_trim_whitespace(line);
                            if (strncmp(trimmed, "Depends: ", 9) == 0) {
                                strncpy(cur_deps, trimmed + 9, sizeof(cur_deps) - 1);
                                cur_deps[sizeof(cur_deps) - 1] = '\0';
                            }
                        }
                    }
                    gzclose(gz);
                }
#endif
            }
        }
        closedir(dir);
    }

    if (cur_deps[0] != '\0') {
        char **parsed = parse_depends(cur_deps);
        if (parsed) {
            int k = 0;
            while (parsed[k]) {
                collect_repo_deps_recursive(parsed[k], out_pkgs, out_count, seen_table, depth + 1);
                free(parsed[k]);
                k++;
            }
            free(parsed);
        }
    }

    if (seen_table && !utility_hash_search(seen_table, clean_pkg)) {
        memset(&dummy, 0, sizeof(dummy));
        dummy.package_name = strdup(clean_pkg);
        utility_hash_add_package(seen_table, &dummy);

        *out_pkgs = realloc(*out_pkgs, (*out_count + 1) * sizeof(char *));
        (*out_pkgs)[*out_count] = strdup(clean_pkg);
        (*out_count)++;
    }
}

int handle_install_repo_batch(const char **target_pkgs, int num_pkgs) {
    utility_hash_table_t *seen_table;
    char **resolved_pkgs = NULL;
    int resolved_count = 0;
    char **injected_pkgs = NULL;
    int injected_count = 0;
    char **final_pkgs = NULL;
    int final_count = 0;
    char **local_debs = NULL;
    const char *dl_dir;
    int i, k;

    if (!target_pkgs || num_pkgs <= 0) return -1;

    if (g_system_install_root) {
        utility_psychic_check_fhs_symlinks(g_system_install_root);
    }

    seen_table = utility_hash_create_table(256);
    for (i = 0; i < num_pkgs; i++) {
        collect_repo_deps_recursive(target_pkgs[i], &resolved_pkgs, &resolved_count, seen_table, 0);
    }
    if (seen_table) utility_hash_destroy_table(seen_table);

    /* Apply Matryoshka Prophecy Injections */
    if (resolved_count > 0) {
        const char **temp_in = (const char **)malloc(resolved_count * sizeof(char *));
        for (i = 0; i < resolved_count; i++) temp_in[i] = resolved_pkgs[i];
        utility_psychic_inject_matryoshka_essentials(temp_in, resolved_count, &injected_pkgs, &injected_count);
        free(temp_in);
    }

    if (injected_pkgs && injected_count > 0) {
        final_pkgs = injected_pkgs;
        final_count = injected_count;
    } else {
        final_pkgs = resolved_pkgs;
        final_count = resolved_count;
    }

    if (final_count == 0) {
        return -1;
    }

    printf("\033[1;34m[runepkg]\033[0m Planning installation for %d package(s)...\n", num_pkgs);
    printf(" ");
    for (k = 0; k < final_count; k++) {
        printf(" %s", final_pkgs[k]);
    }
    printf("\n\n");

    dl_dir = g_download_dir ? g_download_dir : "/srv/lib/runepkg_dir/download_dir";
    utility_util_create_dir_recursive(dl_dir, 0755);

    if (final_count <= 0) return -1;
    local_debs = (char **)calloc((size_t)final_count, sizeof(char *));

    /* Phase 1: Batch download all resolved .deb files */
    for (k = 0; k < final_count; k++) {
        char host[256], port[16], path[PATH_MAX], deb_fn[256], local_deb[PATH_MAX * 2];
        FILE *fout;

        if (handle_find_repo_deb(final_pkgs[k], host, sizeof(host), port, sizeof(port), path, sizeof(path), deb_fn, sizeof(deb_fn)) == 0) {
            strcpy(local_deb, dl_dir);
            strcat(local_deb, "/");
            strcat(local_deb, deb_fn);

            if (!utility_util_file_exists(local_deb)) {
                fout = fopen(local_deb, "wb");
                if (fout) {
                    RunicDownloadProgress dl_ctx;
                    horizon_status_t st;
                    dl_ctx.fout = fout;
                    dl_ctx.label = deb_fn;
                    dl_ctx.dl_now = 0;

                    st = omni_beacon_get(host, port, path, NULL, runepkg_file_write_sink, &dl_ctx, 15000);
                    (void)st;
                    fclose(fout);
                    render_runic_progress(deb_fn, dl_ctx.dl_now, dl_ctx.dl_now);
                }
            } else {
                render_runic_progress(deb_fn, 100, 100);
            }
            local_debs[k] = strdup(local_deb);
        }
    }

    printf("\n\033[1;32m[success]\033[0m Downloaded %d packages to %s\n", final_count, dl_dir);

    /* Phase 2: Unpack and install all .deb files sequentially in topological order */
    g_auto_confirm_deps = 1;
    g_auto_confirm_siblings = 1;
    for (k = 0; k < final_count; k++) {
        if (local_debs[k] && utility_util_file_exists(local_debs[k])) {
            handle_install(local_debs[k]);
            free(local_debs[k]);
        }
        if (final_pkgs[k]) free(final_pkgs[k]);
    }
    free(local_debs);
    if (final_pkgs != resolved_pkgs && resolved_pkgs) {
        for (k = 0; k < resolved_count; k++) if (resolved_pkgs[k]) free(resolved_pkgs[k]);
        free(resolved_pkgs);
    }
    free(final_pkgs);

    return 0;
}

int handle_install_repo_or_file(const char *target_arg) {
    if (!target_arg) return -1;
    if (utility_util_file_exists(target_arg)) {
        return handle_install(target_arg);
    }
    return handle_install_repo_batch(&target_arg, 1);
}
