#include "utility_defensive.h"
/******************************************************************************
- Filename:    utility_pack.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Debian archive (.deb) reader, ar archive parser, and control/data tar stream extraction
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_portable.h"
#include "utility_package.h"
#include "utility_voidmatter.h"
#include "utility_utilities.h"
#ifdef ENABLE_CPP_FFI
#include "runepkg_ffi.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <libgen.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

/* Define PATH_MAX if not defined */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Verbosity is controlled via utility_util_log_verbose() / utility_util_set_verbose() */

/* --- Package Information Management --- */

/**
 * @brief Initializes a unified PkgInfo structure with NULL values.
 * @param pkg_info Pointer to the PkgInfo structure to initialize.
 */
void utility_pack_init_package_info(PkgInfo *pkg_info) {
    if (!pkg_info) return;
    
    pkg_info->package_name = NULL;
    pkg_info->version = NULL;
    pkg_info->architecture = NULL;
    pkg_info->maintainer = NULL;
    pkg_info->description = NULL;
    pkg_info->depends = NULL;
    pkg_info->pre_depends = NULL;
    pkg_info->provides = NULL;
    pkg_info->build_depends = NULL;
    pkg_info->build_depends_indep = NULL;
    pkg_info->build_depends_arch = NULL;
    pkg_info->conflicts = NULL;
    pkg_info->breaks = NULL;
    pkg_info->recommends = NULL;
    pkg_info->suggests = NULL;
    pkg_info->installed_size = NULL;
    pkg_info->section = NULL;
    pkg_info->priority = NULL;
    pkg_info->homepage = NULL;
    pkg_info->filename = NULL;
    pkg_info->multi_arch = NULL;
    pkg_info->source_name = NULL;
    pkg_info->preinst = NULL;
    pkg_info->postinst = NULL;
    pkg_info->prerm = NULL;
    pkg_info->postrm = NULL;
    pkg_info->md5_verified = 0;
    pkg_info->control_dir_path = NULL;
    pkg_info->data_dir_path = NULL;
    pkg_info->extraction_workspace_path = NULL;
    pkg_info->file_list = NULL;
    pkg_info->file_count = 0;
}

/**
 * @brief Frees all allocated memory in a unified PkgInfo structure.
 * @param pkg_info Pointer to the PkgInfo structure to free.
 */
void utility_pack_free_package_info(PkgInfo *pkg_info) {
    if (!pkg_info) return;
    
    utility_util_free_and_null(&pkg_info->package_name);
    utility_util_free_and_null(&pkg_info->version);
    utility_util_free_and_null(&pkg_info->architecture);
    utility_util_free_and_null(&pkg_info->maintainer);
    utility_util_free_and_null(&pkg_info->description);
    utility_util_free_and_null(&pkg_info->depends);
    utility_util_free_and_null(&pkg_info->pre_depends);
    utility_util_free_and_null(&pkg_info->provides);
    utility_util_free_and_null(&pkg_info->build_depends);
    utility_util_free_and_null(&pkg_info->build_depends_indep);
    utility_util_free_and_null(&pkg_info->build_depends_arch);
    utility_util_free_and_null(&pkg_info->conflicts);
    utility_util_free_and_null(&pkg_info->breaks);
    utility_util_free_and_null(&pkg_info->recommends);
    utility_util_free_and_null(&pkg_info->suggests);
    utility_util_free_and_null(&pkg_info->installed_size);
    utility_util_free_and_null(&pkg_info->section);
    utility_util_free_and_null(&pkg_info->priority);
    utility_util_free_and_null(&pkg_info->homepage);
    utility_util_free_and_null(&pkg_info->filename);
    utility_util_free_and_null(&pkg_info->multi_arch);
    utility_util_free_and_null(&pkg_info->source_name);
    utility_util_free_and_null(&pkg_info->preinst);
    utility_util_free_and_null(&pkg_info->postinst);
    utility_util_free_and_null(&pkg_info->prerm);
    utility_util_free_and_null(&pkg_info->postrm);
    utility_util_free_and_null(&pkg_info->control_dir_path);
    utility_util_free_and_null(&pkg_info->data_dir_path);
    utility_util_free_and_null(&pkg_info->extraction_workspace_path);

    if (pkg_info->file_list) {
        int i;
        for (i = 0; i < pkg_info->file_count; i++) {
            utility_util_free_and_null(&pkg_info->file_list[i]);
        }
        free(pkg_info->file_list);
        pkg_info->file_list = NULL;
    }
    pkg_info->file_count = 0;
}

/**
 * @brief Creates a unique extraction directory name based on package info.
 * @param base_dir The base directory where extraction should occur.
 * @param deb_filename The name of the .deb file.
 * @return A dynamically allocated string with the full extraction path, or NULL on error.
 */
char *utility_pack_create_extraction_path(const char *base_dir, const char *deb_filename) {
    char *deb_copy;
    char *base_name;
    char *dot;
    char *extraction_path;

    if (!base_dir || !deb_filename) {
        utility_util_error("create_extraction_path: NULL base_dir or deb_filename.\n");
        return NULL;
    }
    
    deb_copy = strdup(deb_filename);
    if (!deb_copy) {
        utility_util_error("Memory allocation failed for deb filename copy.\n");
        return NULL;
    }
    
    base_name = basename(deb_copy);
    
    dot = strrchr(base_name, '.');
    if (dot && strcmp(dot, ".deb") == 0) {
        *dot = '\0';
    }
    
    extraction_path = utility_util_concat_path(base_dir, base_name);
    
    utility_util_free_and_null(&deb_copy);
    return extraction_path;
}

/* --- Control File Parsing --- */

/**
 * @brief Parses a control file and extracts package information.
 * @param control_file_path The path to the control file.
 * @param pkg_info Pointer to package info structure to populate.
 * @return 0 on success, -1 on failure.
 */
int utility_pack_parse_control_file(const char *control_file_path, PkgInfo *pkg_info) {
    char *control_dir_copy;
    char *dir_name;
    char *p;

    if (!control_file_path || !pkg_info) {
        utility_util_error("parse_control_file: NULL control_file_path or pkg_info.\n");
        return -1;
    }
    
    utility_util_log_verbose("Parsing control file: %s\n", control_file_path);
    
    if (!utility_util_file_exists(control_file_path)) {
        utility_util_error("Control file not found: %s\n", control_file_path);
        return -1;
    }
    
    pkg_info->package_name = utility_util_get_config_value(control_file_path, "Package", ':');
    pkg_info->version = utility_util_get_config_value(control_file_path, "Version", ':');
    pkg_info->architecture = utility_util_get_config_value(control_file_path, "Architecture", ':');
    pkg_info->maintainer = utility_util_get_config_value(control_file_path, "Maintainer", ':');
    pkg_info->description = utility_util_get_config_value(control_file_path, "Description", ':');
    pkg_info->depends = utility_util_get_config_value(control_file_path, "Depends", ':');
    pkg_info->pre_depends = utility_util_get_config_value(control_file_path, "Pre-Depends", ':');
    pkg_info->provides = utility_util_get_config_value(control_file_path, "Provides", ':');
    pkg_info->build_depends = utility_util_get_config_value(control_file_path, "Build-Depends", ':');
    pkg_info->build_depends_indep = utility_util_get_config_value(control_file_path, "Build-Depends-Indep", ':');
    pkg_info->build_depends_arch = utility_util_get_config_value(control_file_path, "Build-Depends-Arch", ':');
    pkg_info->conflicts = utility_util_get_config_value(control_file_path, "Conflicts", ':');
    pkg_info->breaks = utility_util_get_config_value(control_file_path, "Breaks", ':');
    pkg_info->recommends = utility_util_get_config_value(control_file_path, "Recommends", ':');
    pkg_info->suggests = utility_util_get_config_value(control_file_path, "Suggests", ':');
    pkg_info->installed_size = utility_util_get_config_value(control_file_path, "Installed-Size", ':');
    pkg_info->section = utility_util_get_config_value(control_file_path, "Section", ':');
    pkg_info->priority = utility_util_get_config_value(control_file_path, "Priority", ':');
    pkg_info->homepage = utility_util_get_config_value(control_file_path, "Homepage", ':');
    pkg_info->multi_arch = utility_util_get_config_value(control_file_path, "Multi-Arch", ':');
    pkg_info->source_name = utility_util_get_config_value(control_file_path, "Source", ':');

    /* Check for maintainer scripts in control directory */
    control_dir_copy = strdup(control_file_path);
    dir_name = dirname(control_dir_copy);

    p = utility_util_concat_path(dir_name, "preinst");
    if (utility_util_file_exists(p)) pkg_info->preinst = strdup(p);
    free(p);

    p = utility_util_concat_path(dir_name, "postinst");
    if (utility_util_file_exists(p)) pkg_info->postinst = strdup(p);
    free(p);

    p = utility_util_concat_path(dir_name, "prerm");
    if (utility_util_file_exists(p)) pkg_info->prerm = strdup(p);
    free(p);

    p = utility_util_concat_path(dir_name, "postrm");
    if (utility_util_file_exists(p)) pkg_info->postrm = strdup(p);
    free(p);

    free(control_dir_copy);

    if (!pkg_info->package_name) {
        utility_util_error("Failed to parse Package name from control file.\n");
        return -1;
    }
    
    if (!pkg_info->version) {
        utility_util_error("Failed to parse Version from control file.\n");
        return -1;
    }
    
    if (!pkg_info->architecture) {
        utility_util_error("Failed to parse Architecture from control file.\n");
        return -1;
    }
    
    utility_util_log_verbose("Successfully parsed control file for package: %s %s (%s)\n", 
                             pkg_info->package_name, pkg_info->version, pkg_info->architecture);
    
    return 0;
}

/* --- Main Package Processing Function --- */

/**
 * @brief Extracts a .deb package and collects package information.
 * @param deb_path The full path to the .deb package file.
 * @param control_dir The directory where the package should be extracted.
 * @param pkg_info Pointer to package info structure to populate.
 * @return 0 on success, -1 on failure.
 */
int utility_pack_extract_and_collect_info(const char *deb_path, const char *control_dir, PkgInfo *pkg_info) {
    char *deb_copy_for_basename;
    char *package_extract_dir;
    char *control_file_path;
#ifdef ENABLE_CPP_FFI
    char sanitized_pkg_dir[PATH_MAX];
#endif

    if (!deb_path || !control_dir || !pkg_info) {
        utility_util_error("extract_and_collect_info: NULL parameter provided.\n");
        return -1;
    }
    
    utility_util_log_verbose("Starting package extraction and info collection for: %s\n", deb_path);
    
    utility_pack_init_package_info(pkg_info);
    
    if (!utility_util_file_exists(deb_path)) {
        utility_log_verbose(".deb file not found: %s\n", deb_path);
        return -1;
    }
    
    deb_copy_for_basename = strdup(deb_path);
    if (!deb_copy_for_basename) {
        utility_util_error("Memory allocation failed for deb path copy.\n");
        return -1;
    }
    pkg_info->filename = strdup(basename(deb_copy_for_basename));
    utility_util_free_and_null(&deb_copy_for_basename);
    
    if (!pkg_info->filename) {
        utility_util_error("Failed to store package filename.\n");
        return -1;
    }
    
    package_extract_dir = utility_pack_create_extraction_path(control_dir, deb_path);
    if (!package_extract_dir) {
        utility_util_error("Failed to create extraction directory path.\n");
        utility_pack_free_package_info(pkg_info);
        return -1;
    }

#ifdef ENABLE_CPP_FFI
    if (!utility_security_sanitize_path(control_dir, package_extract_dir, sanitized_pkg_dir, sizeof(sanitized_pkg_dir))) {
        utility_util_security_blocked("Package extraction workspace path fails security sanitization: %s\n", package_extract_dir);
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
#endif

    utility_util_log_verbose("Extracting to directory: %s\n", package_extract_dir);
    
    if (utility_util_extract_deb_complete(deb_path, package_extract_dir) != 0) {
        utility_util_error("Failed to extract .deb package.\n");
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
    
    pkg_info->control_dir_path = utility_util_concat_path(package_extract_dir, "control");
    pkg_info->data_dir_path = utility_util_concat_path(package_extract_dir, "data");
    pkg_info->extraction_workspace_path = strdup(package_extract_dir);

    if (!pkg_info->control_dir_path || !pkg_info->data_dir_path || !pkg_info->extraction_workspace_path) {
        utility_util_error("Failed to create control/data directory paths.\n");
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
    
    control_file_path = utility_util_concat_path(pkg_info->control_dir_path, "control");
    if (!control_file_path) {
        utility_util_error("Failed to create control file path.\n");
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
    
    if (utility_pack_parse_control_file(control_file_path, pkg_info) != 0) {
        utility_util_error("Failed to parse control file.\n");
        utility_util_free_and_null(&control_file_path);
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
    
    if (utility_pack_collect_file_list(pkg_info->data_dir_path, pkg_info) != 0) {
        utility_util_error("Failed to collect package file list.\n");
        utility_util_free_and_null(&control_file_path);
        utility_util_free_and_null(&package_extract_dir);
        utility_pack_free_package_info(pkg_info);
        return -1;
    }
    
    utility_util_free_and_null(&control_file_path);
    utility_util_free_and_null(&package_extract_dir);
    
    utility_util_log_verbose("Package extraction and info collection completed successfully.\n");
    return 0;
}

/* --- File List Collection --- */

/**
 * @brief Recursively collects all files in a directory.
 */
static int collect_files_recursive(const char *dir_path, const char *base_path, char ***file_list, int *file_count, int *capacity) {
    DIR *dp = opendir(dir_path);
    struct dirent *entry;

    if (!dp) {
        utility_util_log_verbose("Could not open directory: %s\n", dir_path);
        return 0;
    }
    
    while ((entry = readdir(dp)) != NULL) {
        char *full_path;
        struct stat st;

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        
        full_path = utility_util_concat_path(dir_path, entry->d_name);
        if (!full_path) {
            closedir(dp);
            return -1;
        }
        
        if (lstat(full_path, &st) != 0) {
            utility_util_free_and_null(&full_path);
            continue;
        }
        
        if (S_ISDIR(st.st_mode)) {
            if (collect_files_recursive(full_path, base_path, file_list, file_count, capacity) != 0) {
                utility_util_free_and_null(&full_path);
                closedir(dp);
                return -1;
            }
        } else if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
            const char *relative_path = full_path;
            if (strncmp(full_path, base_path, strlen(base_path)) == 0) {
                relative_path = full_path + strlen(base_path);
                if (relative_path[0] == '/') {
                    relative_path++;
                }
            }
            
            if (*file_count >= *capacity) {
                char **new_list;
                *capacity = (*capacity == 0) ? 32 : (*capacity * 2);
                new_list = realloc(*file_list, sizeof(char*) * (*capacity));
                if (!new_list) {
                    utility_util_error("Failed to reallocate memory for file list.\n");
                    utility_util_free_and_null(&full_path);
                    closedir(dp);
                    return -1;
                }
                *file_list = new_list;
            }
            
            (*file_list)[*file_count] = strdup(relative_path);
            if (!(*file_list)[*file_count]) {
                utility_util_error("Failed to duplicate file path string.\n");
                utility_util_free_and_null(&full_path);
                closedir(dp);
                return -1;
            }
            (*file_count)++;
            
            utility_util_log_verbose("Added file to list: %s\n", relative_path);
        }
        
        utility_util_free_and_null(&full_path);
    }
    
    closedir(dp);
    return 0;
}

/**
 * @brief Collects a list of all files contained in the package data directory.
 * @param data_dir_path The path to the extracted data directory.
 * @param pkg_info Pointer to package info structure to populate with file list.
 * @return 0 on success, -1 on failure.
 */
int utility_pack_collect_file_list(const char *data_dir_path, PkgInfo *pkg_info) {
    int capacity = 0;

    if (!data_dir_path || !pkg_info) {
        utility_util_error("collect_file_list: NULL data_dir_path or pkg_info.\n");
        return -1;
    }
    
    utility_util_log_verbose("Collecting file list from: %s\n", data_dir_path);
    
    if (!utility_util_file_exists(data_dir_path)) {
        utility_util_log_verbose("Data directory does not exist or is empty: %s\n", data_dir_path);
        pkg_info->file_list = NULL;
        pkg_info->file_count = 0;
        return 0;
    }
    
    pkg_info->file_count = 0;
    pkg_info->file_list = NULL;
    
    if (collect_files_recursive(data_dir_path, data_dir_path, &pkg_info->file_list, &pkg_info->file_count, &capacity) != 0) {
        utility_util_error("Failed to collect files from data directory.\n");
        return -1;
    }
    
    utility_util_log_verbose("Collected %d files from package data directory.\n", pkg_info->file_count);
    return 0;
}

/* --- Display Functions --- */

/**
 * @brief Prints package information in a readable format.
 * @param pkg_info Pointer to the package info structure to display.
 */
void utility_pack_print_package_info(const PkgInfo *pkg_info) {
    if (!pkg_info) {
        printf("No package information available.\n");
        return;
    }
    
    printf("Package Information:\n");
    printf("===================\n");
    
    if (pkg_info->package_name) {
        printf("Package:      %s\n", pkg_info->package_name);
    }
    if (pkg_info->version) {
        printf("Version:      %s\n", pkg_info->version);
    }
    if (pkg_info->architecture) {
        printf("Architecture: %s\n", pkg_info->architecture);
    }
    if (pkg_info->maintainer) {
        printf("Maintainer:   %s\n", pkg_info->maintainer);
    }
    if (pkg_info->section) {
        printf("Section:      %s\n", pkg_info->section);
    }
    if (pkg_info->priority) {
        printf("Priority:     %s\n", pkg_info->priority);
    }
    if (pkg_info->installed_size) {
        printf("Installed-Size: %s\n", pkg_info->installed_size);
    }
    if (pkg_info->depends) {
        printf("Depends:      %s\n", pkg_info->depends);
    }
    if (pkg_info->pre_depends) {
        printf("Pre-Depends:  %s\n", pkg_info->pre_depends);
    }
    if (pkg_info->provides) {
        printf("Provides:     %s\n", pkg_info->provides);
    }
    if (pkg_info->build_depends) {
        printf("Build-Depends: %s\n", pkg_info->build_depends);
    }
    if (pkg_info->build_depends_indep) {
        printf("Build-Depends-Indep: %s\n", pkg_info->build_depends_indep);
    }
    if (pkg_info->build_depends_arch) {
        printf("Build-Depends-Arch: %s\n", pkg_info->build_depends_arch);
    }
    if (pkg_info->conflicts) {
        printf("Conflicts:    %s\n", pkg_info->conflicts);
    }
    if (pkg_info->breaks) {
        printf("Breaks:       %s\n", pkg_info->breaks);
    }
    if (pkg_info->recommends) {
        printf("Recommends:   %s\n", pkg_info->recommends);
    }
    if (pkg_info->suggests) {
        printf("Suggests:     %s\n", pkg_info->suggests);
    }
    if (pkg_info->homepage) {
        printf("Homepage:     %s\n", pkg_info->homepage);
    }
    if (pkg_info->description) {
        printf("Description:  %s\n", pkg_info->description);
    }
    
    printf("\nExtraction Paths:\n");
    if (pkg_info->filename) {
        printf("Filename:     %s\n", pkg_info->filename);
    }
    if (pkg_info->control_dir_path) {
        printf("Control Dir:  %s\n", pkg_info->control_dir_path);
    }
    if (pkg_info->data_dir_path) {
        printf("Data Dir:     %s\n", pkg_info->data_dir_path);
    }
    
    printf("\nPackage Contents (%d files):\n", pkg_info->file_count);
    if (pkg_info->file_count > 0 && pkg_info->file_list) {
        int i;
        printf("========================\n");
        for (i = 0; i < pkg_info->file_count; i++) {
            printf("  %s\n", pkg_info->file_list[i]);
        }
    } else {
        printf("  (No files or empty package)\n");
    }
    printf("\n");
}

void utility_pack_cleanup_extraction_workspace(const PkgInfo *pkg_info) {
    if (!pkg_info) return;

    if (pkg_info->extraction_workspace_path) {
        utility_util_log_verbose("cleanup: removing extraction workspace: %s\n", pkg_info->extraction_workspace_path);
        utility_voidmatter_remove(NULL, pkg_info->extraction_workspace_path);
    } else {
        /* Fallback for older structs/partial info */
        if (pkg_info->control_dir_path) {
            utility_util_log_verbose("cleanup: removing control dir: %s\n", pkg_info->control_dir_path);
            utility_voidmatter_remove(NULL, pkg_info->control_dir_path);
        }
        if (pkg_info->data_dir_path) {
            utility_util_log_verbose("cleanup: removing data dir: %s\n", pkg_info->data_dir_path);
            utility_voidmatter_remove(NULL, pkg_info->data_dir_path);
        }
    }
}
