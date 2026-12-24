/******************************************************************************
- Filename:    utility_utilities.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-02
- Description: Essential utility function declarations, macro definitions, and helper function headers
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_UTILITIES_H
#define UTILITY_UTILITIES_H

#include <stddef.h>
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
} utility_tri_pkg_dep_t;

#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

int utility_util_parse_yes_no(const char *s, int default_val);
int utility_util_confirm(const char *prompt);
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

utility_tri_pkg_dep_t **utility_tri_pkg_dep_parse(const char *depends);
void utility_tri_pkg_dep_free(utility_tri_pkg_dep_t **deps);

char *utility_util_get_config_value(const char *path, const char *key, char sep);
int utility_util_create_dir_recursive(const char *path, mode_t mode);
void utility_util_print_columns(const char *items[], int count, const char *prefix);
const char* utility_util_find_version_separator(const char *s);

void utility_util_set_verbose(int verbose);
int utility_util_get_verbose(void);
int utility_log_init_ex(const char *log_dir, const char *timestamp, const char *root_label);
int utility_log_init(const char *log_dir, const char *timestamp);
void utility_log_write(const char *level, const char *fmt, ...);
void utility_log_fail(const char *err_msg, const char *log_dir);
void utility_log_close(int clean_up_enabled);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_UTILITIES_H */
