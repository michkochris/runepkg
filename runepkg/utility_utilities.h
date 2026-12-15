/******************************************************************************
- Filename:    utility_utilities.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-02
- Description: Essential utility function declarations, macro definitions, and helper function headers
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_UTIL_H
#define UTILITY_UTIL_H

#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "utility_portable.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    char *package;
    char *constraint;
    char *qualifier;
} Dependency;

#include "utility_defensive.h"

#define runepkg_secure_malloc utility_secure_malloc
#define runepkg_secure_calloc utility_secure_calloc
#define runepkg_secure_realloc utility_secure_realloc
#define runepkg_secure_strdup utility_secure_strdup
#define runepkg_secure_strndup utility_secure_strndup
#define runepkg_secure_snprintf utility_secure_snprintf
#define runepkg_secure_sprintf utility_secure_sprintf
#define runepkg_log_verbose utility_util_log_verbose

bool utility_util_parse_yes_no(const char *s, bool default_val);
bool utility_util_confirm(const char *prompt);
void utility_util_log_verbose(const char *format, ...);
void utility_log_verbose(const char *format, ...);
int utility_util_extract_deb_complete(const char *deb_path, const char *extract_dir);
int utility_util_canonicalize_usrmerge_path(const char *in_path, char *out_buf, size_t out_size);
void utility_util_log_debug(const char *format, ...);
void utility_util_error(const char *format, ...);
void utility_util_security_blocked(const char *format, ...);
void utility_util_free_and_null(char **ptr);
char *utility_util_trim_whitespace(char *str);
char *utility_util_safe_strncpy(char *dest, const char *src, size_t n);
char *utility_util_concat_path(const char *dir, const char *file);
char *utility_secure_path_concat(const char *dir, const char *file);
int utility_util_compare_versions(const char *v1, const char *v2);
int utility_util_check_version_constraint(const char *installed_version, const char *constraint);
char *utility_util_expand_vars(const char *input);
int utility_util_file_exists(const char *filepath);
int utility_util_is_directory(const char *path);
int utility_util_is_dir_empty(const char *path);
char *utility_util_read_file_content(const char *filepath, size_t *file_size);

Dependency **parse_depends_with_constraints(const char *depends);
void free_dependencies(Dependency **deps);

char *utility_util_get_config_value(const char *path, const char *key, char sep);
int utility_util_create_dir_recursive(const char *path, mode_t mode);
void utility_util_print_columns(const char *items[], int count, const char *prefix);
int utility_util_get_package_suggestions(const char *search_name, const char *db_dir, char suggestions[][PATH_MAX], int max_suggestions);
const char* utility_util_find_version_separator(const char *s);

int utility_log_init(const char *log_dir, const char *timestamp);
void utility_log_write(const char *level, const char *fmt, ...);
void utility_log_fail(const char *err_msg, const char *log_dir);
void utility_log_close(int clean_up_enabled);

#ifndef runepkg_log_fail
#define runepkg_log_fail utility_log_fail
#define runepkg_log_write utility_log_write
#define runepkg_log_init utility_log_init
#define runepkg_log_close utility_log_close
#define runepkg_util_free_and_null utility_util_free_and_null
#define runepkg_util_error utility_util_error
#define runepkg_util_compare_versions utility_util_compare_versions
#define runepkg_util_trim_whitespace utility_util_trim_whitespace
#define runepkg_util_safe_strncpy utility_util_safe_strncpy
#define runepkg_util_concat_path utility_util_concat_path
#define runepkg_util_is_directory utility_util_is_directory
#define runepkg_util_file_exists utility_util_file_exists
#define runepkg_util_copy_file utility_util_copy_file
#define runepkg_util_is_dir_empty utility_util_is_dir_empty
#define runepkg_util_get_package_suggestions utility_util_get_package_suggestions
#define runepkg_util_print_columns utility_util_print_columns
#define runepkg_util_canonicalize_usrmerge_path utility_util_canonicalize_usrmerge_path
#define runepkg_util_create_dir_recursive utility_util_create_dir_recursive
#define runepkg_util_is_path_under_dir utility_util_is_path_under_dir
#define runepkg_util_execute_command utility_util_execute_command
#define runepkg_util_execute_command_silent utility_util_execute_command_silent
#define runepkg_util_execute_command_sandbox utility_util_execute_command_sandbox
#define runepkg_util_create_deb utility_util_create_deb
#define runepkg_util_extract_deb_complete utility_util_extract_deb_complete
#define runepkg_util_find_version_separator utility_util_find_version_separator
#define runepkg_util_get_config_value utility_util_get_config_value
#define runepkg_util_check_version_constraint utility_util_check_version_constraint
#endif

const char *utility_util_resolve_build_target(const char *arg, const char *build_dir);
#define runepkg_util_resolve_build_target utility_util_resolve_build_target

#endif /* UTILITY_UTIL_H */
