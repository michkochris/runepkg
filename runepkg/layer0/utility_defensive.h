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
#define UTILITY_MAX_STRING_LEN      (1024 * 1024)  /* 1MB max string */
#define UTILITY_MAX_PATH_LEN        4096           /* 4KB max path */
#define UTILITY_MAX_FILE_COUNT      100000         /* 100K max files */
#define UTILITY_MAX_ALLOC_SIZE      (256 * 1024 * 1024) /* 256MB max allocation */

/* --- Defensive Return Codes --- */
typedef enum {
    UTILITY_SUCCESS = 0,
    UTILITY_ERROR = -1,
    UTILITY_ERROR_NULL_POINTER = -2,
    UTILITY_ERROR_INVALID_SIZE = -3,
    UTILITY_ERROR_MEMORY_ALLOCATION = -4,
    UTILITY_ERROR_BUFFER_OVERFLOW = -5,
    UTILITY_ERROR_INVALID_INPUT = -6,
    UTILITY_ERROR_SIZE_LIMIT = -7,
    UTILITY_ERR_NOT_IMPLEMENTED = -8,
    UTILITY_ERR_LIVE_ROOT_BLOCKED = -9,
    UTILITY_ERR_ARCH_MISMATCH = -10,
    UTILITY_ERR_PROTOCOL = -11,
    UTILITY_ERR_TRUNCATED = -12,
    UTILITY_ERR_CHECKSUM = -13,
    UTILITY_ERR_NET = -14,
    UTILITY_ERR_SEC_OVERFLOW = -15,
    UTILITY_ERR_SEC_TRAVERSAL = -16,
    UTILITY_ERR_SEC_SYMLINK_ESCAPE = -17,
    UTILITY_ERR_SEC_BOMB_CAP = -18,
    UTILITY_ERR_SEC_FAULT_STATE = -19,
    UTILITY_ERR_SEC_PEERCRED = -20
} utility_error_t;

/* --- Secure Memory Management --- */
void *utility_secure_malloc(size_t size);
void *utility_secure_calloc(size_t num, size_t size);
void *utility_secure_realloc(void *ptr, size_t size);
char *utility_secure_strdup(const char *s);
char *utility_secure_strndup(const char *s, size_t max_len);
int   utility_secure_snprintf(char *buf, size_t bufsz, const char *fmt, ...);
char *utility_secure_strcpy(char *dest, size_t dest_size, const char *src);
void  utility_secure_free(void *ptr_to_ptr, size_t sz);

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

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_DEFENSIVE_H */
