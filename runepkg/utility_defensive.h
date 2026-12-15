/******************************************************************************
- Filename:    utility_defensive.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Security-hardened memory management utilities and defensive programming declarations
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_DEFENSIVE_H
#define UTILITY_DEFENSIVE_H

#include "utility_portable.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- Security Limits --- */
#define RUNEPKG_MAX_STRING_LEN      (1024 * 1024)  /* 1MB max string */
#define RUNEPKG_MAX_PATH_LEN        4096           /* 4KB max path */
#define RUNEPKG_MAX_FILE_COUNT      100000         /* 100K max files */
#define RUNEPKG_MAX_ALLOC_SIZE      (256 * 1024 * 1024) /* 256MB max allocation */

/* --- Defensive Return Codes --- */
typedef enum {
    UTILITY_SUCCESS = 0,
    UTILITY_ERROR = -1,
    RUNEPKG_SUCCESS = 0,
    RUNEPKG_ERROR = -1,
    RUNEPKG_ERROR_NULL_POINTER = -1,
    RUNEPKG_ERROR_INVALID_SIZE = -2,
    RUNEPKG_ERROR_MEMORY_ALLOCATION = -3,
    RUNEPKG_ERROR_BUFFER_OVERFLOW = -4,
    RUNEPKG_ERROR_INVALID_INPUT = -5,
    RUNEPKG_ERROR_SIZE_LIMIT = -6
} utility_error_t;

typedef utility_error_t runepkg_error_t;

/* --- Secure Memory Management --- */
void *utility_secure_malloc(size_t size);
void *utility_secure_calloc(size_t num, size_t size);
void *utility_secure_realloc(void *ptr, size_t size);
char *utility_secure_strdup(const char *s);
char *utility_secure_strndup(const char *s, size_t max_len);
int   utility_secure_snprintf(char *buf, size_t bufsz, const char *fmt, ...);
char *utility_secure_strcpy(char *dest, size_t dest_size, const char *src);
void  utility_secure_free(void **ptr, size_t sz);

utility_error_t utility_defensive_secure_strcpy(char* dest, size_t dest_size, const char* src);
utility_error_t utility_defensive_secure_strcat(char* dest, size_t dest_size, const char* src);

char* utility_secure_path_concat(const char *dir, const char *file);
char* utility_secure_sprintf(size_t max_len, const char *format, ...);

utility_error_t utility_validate_pointer(const void *ptr, const char *name);
utility_error_t utility_validate_string(const char *str, size_t max_len, const char *name);
utility_error_t utility_validate_size(size_t size, size_t max_size, const char *name);
utility_error_t utility_validate_file_count(int count);
utility_error_t utility_validate_path(const char *path);
const char *utility_error_string(utility_error_t error);

utility_error_t utility_defensive_check_critical_host_package(const char *pkg_name, const char *install_root);
utility_error_t utility_defensive_validate_conflicts(const char *pkg_name, const char *pkg_version, char *error_buf, size_t err_size);

#define runepkg_secure_malloc utility_secure_malloc
#define runepkg_secure_calloc utility_secure_calloc
#define runepkg_secure_realloc utility_secure_realloc
#define runepkg_secure_strdup utility_secure_strdup
#define runepkg_secure_strndup utility_secure_strndup
#define runepkg_secure_snprintf utility_secure_snprintf
#define runepkg_secure_strcpy utility_defensive_secure_strcpy
#define runepkg_secure_free utility_secure_free
#define runepkg_validate_path utility_validate_path
#define runepkg_validate_pointer utility_validate_pointer
#define runepkg_validate_string utility_validate_string
#define runepkg_validate_size utility_validate_size
#define runepkg_validate_file_count utility_validate_file_count
#define runepkg_error_string utility_error_string

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_DEFENSIVE_H */
