/******************************************************************************
- Filename:    utility_hashtable.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-02
- Description: Package hash table data structure definitions and search function declarations
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_HASH_H
#define UTILITY_HASH_H

#include "utility_portable.h"
#include <stddef.h>

/* --- Hash Table Configuration --- */
#define INITIAL_HASH_TABLE_SIZE 2
#define GROW_LOAD_FACTOR_THRESHOLD 0.75
#define SHRINK_LOAD_FACTOR_THRESHOLD 0.25
#define MIN_HASH_TABLE_SIZE 2
#define MAX_SUGGESTIONS 10

/* --- Unified PkgInfo Structure --- */
/* This is the unified struct that will be used across the application.
 * It's the single source of truth for all package data. */
typedef struct PkgInfo {
    char *package_name;
    char *version;
    char *architecture;
    char *maintainer;
    char *description;
    char *depends;
    char *pre_depends; /* Support for critical pre-dependencies */
    char *provides; /* Added support for Virtual Packages */
    char *build_depends; /* NEW: Support for Build-Depends */
    char *build_depends_indep;
    char *build_depends_arch;
    char *conflicts;
    char *breaks;
    char *recommends;
    char *suggests;
    char *installed_size;
    char *section;
    char *priority;
    char *homepage;
    char *filename;
    char *multi_arch;  /* Support for Multi-Arch: same/foreign/allowed */
    char *source_name; /* Support for Source: pkg (version) */
    char *preinst;
    char *postinst;
    char *prerm;
    char *postrm;
    int md5_verified;
    char **file_list;
    int file_count;
    char *control_dir_path; /* Re-added: Path to the extracted 'control' directory. */
    char *data_dir_path;    /* Re-added: Path to the extracted 'data' directory. */
    char *extraction_workspace_path; /* NEW: The top-level extraction directory. */
} PkgInfo;

/* --- Hash Table Node Structure --- */
typedef struct utility_hash_node {
    PkgInfo data; /* Use the new PkgInfo struct */
    struct utility_hash_node *next;
} utility_hash_node_t;

/* --- Provides Mapping Node --- */
typedef struct utility_provides_node {
    char *virtual_name;
    struct utility_hash_node *provider;
    struct utility_provides_node *next;
} utility_provides_node_t;

/* --- Hash Table Structure --- */
typedef struct utility_hash_table {
    utility_hash_node_t **buckets;
    size_t size;
    size_t count;
    utility_provides_node_t **provides_buckets;
    size_t provides_size;
} utility_hash_table_t;

/* --- Global Variables --- */
#ifdef __cplusplus
extern "C" {
#endif

extern int g_verbose_mode;
extern utility_hash_table_t *utility_main_hash_table;

/* --- Function Prototypes --- */

/**
 * @brief Creates and initializes a new hash table.
 * @param initial_size The desired initial size of the hash table.
 * @return A pointer to the new hash table, or NULL on failure.
 */
utility_hash_table_t* utility_hash_create_table(size_t initial_size);

/**
 * @brief Searches the hash table for a package.
 * @param table A pointer to the hash table.
 * @param name The name of the package to search for.
 * @return A pointer to the package info, or NULL if not found.
 */
PkgInfo* utility_hash_search(utility_hash_table_t *table, const char *name);

/**
 * @brief Adds a package to the hash table with deep copy.
 * @param table A pointer to the hash table.
 * @param pkg_info The package info to add.
 * @return 0 on success, -1 on failure.
 */
int utility_hash_add_package(utility_hash_table_t *table, const PkgInfo *pkg_info);

/**
 * @brief Removes a package from the hash table.
 * @param table A pointer to the hash table.
 * @param name The name of the package to remove.
 */
void utility_hash_remove_package(utility_hash_table_t *table, const char *name);

/**
 * @brief Destroys the hash table and frees all memory.
 * @param table A pointer to the hash table to destroy.
 */
void utility_hash_destroy_table(utility_hash_table_t *table);

/**
 * @brief Clears all entries from the hash table without destroying the table itself.
 * @param table A pointer to the hash table to clear.
 */
void utility_hash_clear_table(utility_hash_table_t *table);

/**
 * @brief Prints package information from the hash table.
 * @param pkg_info A pointer to the package info to print.
 */
void utility_hash_print_package_info(const PkgInfo *pkg_info);

/**
 * @brief Lists all packages in the hash table.
 * @param table A pointer to the hash table.
 */
void utility_hash_list_packages(utility_hash_table_t *table);

/**
 * @brief Checks if a package is provided as a virtual package in the hash table.
 * @param table A pointer to the hash table.
 * @param pkg_name The name of the package to check.
 * @return 1 if provided, 0 otherwise.
 */
int is_package_provided_by_table(utility_hash_table_t *table, const char *pkg_name);

/**
 * @brief Frees all allocated memory in a hash package info structure.
 * @param pkg_info Pointer to the package info structure to free.
 */
void utility_hash_free_package_info(PkgInfo *pkg_info);

#define utility_main_hash_table utility_main_hash_table
#define utility_hash_create_table utility_hash_create_table
#define utility_hash_search utility_hash_search
#define utility_hash_add_package utility_hash_add_package
#define utility_hash_remove_package utility_hash_remove_package
#define utility_hash_destroy_table utility_hash_destroy_table
#define utility_hash_clear_table utility_hash_clear_table
#define utility_hash_print_package_info utility_hash_print_package_info
#define utility_hash_list_packages utility_hash_list_packages
#define utility_hash_free_package_info utility_hash_free_package_info

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_HASH_H */
