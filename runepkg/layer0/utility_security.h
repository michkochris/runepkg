/******************************************************************************
- Filename:    utility_security.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-25
- Description: Layer 0 Pure ANSI C89 Unified Security Primitives (Zero-Heap):
               - Constant-time byte compare (utility_sec_ct_memcmp)
               - Volatile dead-store-proof wipe (utility_sec_zeroize)
               - Checked overflow-safe u64 / size_t arithmetic
               - Path confinement & mid-archive symlink-swap detector
               - Codec decompression bomb & HTTP framing resource caps
               - Kernel SO_PEERCRED / SO_PEERSEC credential extractor
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_SECURITY_H
#define ARCH_UTILS_UTILITY_SECURITY_H

#include "utility_portable.h"
#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- A. Crypto & Memory Hygiene --- */

/* Constant-time byte comparison: returns 0 if equal, non-zero otherwise. */
int  utility_sec_ct_memcmp(const void *a, const void *b, size_t n);

/* Volatile scrub loop immune to dead-store elimination. */
void utility_sec_zeroize(void *ptr, size_t n);

/* --- B. Checked Integer Arithmetic --- */

utility_error_t utility_sec_add_u64(uint64_t a, uint64_t b, uint64_t *out);
utility_error_t utility_sec_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
utility_error_t utility_sec_add_size(size_t a, size_t b, size_t *out);
utility_error_t utility_sec_mul_size(size_t a, size_t b, size_t *out);

/* --- C. Path & Archive Confinement Gate (Zero-Heap) --- */

#define UTILITY_SEC_MAX_SYMLINKS 512U
#define UTILITY_SEC_PATH_CAP     256U

typedef struct {
    char   paths[UTILITY_SEC_MAX_SYMLINKS][UTILITY_SEC_PATH_CAP];
    size_t count;
} utility_sec_symlink_table_t;

/*
 * Validates a relative archive/entry path:
 * rejects NULL, empty, NUL-byte injection within path_len, leading '/',
 * '..' traversal segments, and overlong paths.
 */
utility_error_t utility_sec_path_check(const char *path, size_t path_len);

/* Initialize fixed-capacity zero-heap symlink swap tracker. */
void utility_sec_symlink_init(utility_sec_symlink_table_t *tbl);

/*
 * Record a symlink entry seen during archive traversal.
 * Rejects escaping targets ('/' or '..' traversal) and fails closed if
 * UTILITY_SEC_MAX_SYMLINKS is exceeded.
 */
utility_error_t utility_sec_symlink_record(
    utility_sec_symlink_table_t *tbl,
    const char *link_path,
    const char *target
);

/*
 * Verify that entry_path does not traverse through any previously recorded
 * symlink prefix (defeating mid-archive symlink-swap attacks).
 */
utility_error_t utility_sec_symlink_check_entry(
    const utility_sec_symlink_table_t *tbl,
    const char *entry_path
);

/* --- D. Codec & Network Resource Caps --- */

typedef struct {
    uint64_t max_output_bytes;
    uint32_t max_ratio;        /* e.g. 100 => 100:1 max output/input ratio */
    uint64_t max_window_bytes; /* e.g. 64 MiB max sliding window */
} utility_sec_codec_cap_t;

void utility_sec_codec_cap_defaults(utility_sec_codec_cap_t *cap);

utility_error_t utility_sec_codec_check(
    const utility_sec_codec_cap_t *cap,
    uint64_t in_bytes,
    uint64_t out_bytes,
    uint64_t window_bytes
);

typedef struct {
    size_t   max_header_line_len;
    uint64_t max_chunk_bytes;
    uint32_t max_redirects;
} utility_sec_http_limits_t;

void utility_sec_http_limits_defaults(utility_sec_http_limits_t *lim);

utility_error_t utility_sec_http_check_line(
    const utility_sec_http_limits_t *lim,
    size_t line_len
);

utility_error_t utility_sec_http_check_chunk(
    const utility_sec_http_limits_t *lim,
    uint64_t chunk_len
);

utility_error_t utility_sec_http_check_redirect(
    const utility_sec_http_limits_t *lim,
    uint32_t redirect_count
);

/* --- E. Kernel Credential Extraction Primitive (SO_PEERCRED / SO_PEERSEC) --- */

typedef struct {
    int32_t  pid;
    uint32_t uid;
    uint32_t gid;
    int      has_sec_label;
    char     sec_label[128];
} utility_sec_peercred_t;

utility_error_t utility_sec_get_peercred(
    int sock_fd,
    utility_sec_peercred_t *out
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_SECURITY_H */
