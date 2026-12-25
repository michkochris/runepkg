#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/******************************************************************************
- Filename:    utility_security.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-25
- Description: Layer 0 Pure ANSI C89 Unified Security Primitives (Zero-Heap)
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_security.h"
#include <sys/socket.h>

/* File-scope C89 static assertions */
UTILITY_STATIC_ASSERT(sizeof(uint64_t) == 8U, sec_u64_size);
UTILITY_STATIC_ASSERT(sizeof(utility_sec_peercred_t) >= 144U, sec_peercred_min);

/* ============================================================================
 * A. Crypto & Memory Hygiene
 * ========================================================================== */

int utility_sec_ct_memcmp(const void *a, const void *b, size_t n) {
    const volatile unsigned char *pa = (const volatile unsigned char *)a;
    const volatile unsigned char *pb = (const volatile unsigned char *)b;
    unsigned char diff = 0U;
    size_t i;

    if (n == 0U) {
        return 0;
    }
    if (!a || !b) {
        return 1;
    }
    for (i = 0U; i < n; i++) {
        diff |= (unsigned char)(pa[i] ^ pb[i]);
    }
    return (diff == 0U) ? 0 : 1;
}

void utility_sec_zeroize(void *ptr, size_t n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    size_t i;

    if (!ptr || n == 0U) {
        return;
    }
    for (i = 0U; i < n; i++) {
        p[i] = 0U;
    }
}

/* ============================================================================
 * B. Checked Integer Arithmetic
 * ========================================================================== */

utility_error_t utility_sec_add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    uint64_t max_u64 = UTILITY_U64_C(0xFFFFFFFFUL, 0xFFFFFFFFUL);
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (a > max_u64 - b) {
        *out = 0U;
        return UTILITY_ERR_SEC_OVERFLOW;
    }
    *out = a + b;
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_mul_u64(uint64_t a, uint64_t b, uint64_t *out) {
    uint64_t max_u64 = UTILITY_U64_C(0xFFFFFFFFUL, 0xFFFFFFFFUL);
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (a != 0U && b > max_u64 / a) {
        *out = 0U;
        return UTILITY_ERR_SEC_OVERFLOW;
    }
    *out = a * b;
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_add_size(size_t a, size_t b, size_t *out) {
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (a > SIZE_MAX - b) {
        *out = 0U;
        return UTILITY_ERR_SEC_OVERFLOW;
    }
    *out = a + b;
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_mul_size(size_t a, size_t b, size_t *out) {
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (a != 0U && b > SIZE_MAX / a) {
        *out = 0U;
        return UTILITY_ERR_SEC_OVERFLOW;
    }
    *out = a * b;
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * C. Path & Archive Confinement Gate (Zero-Heap)
 * ========================================================================== */

static const char *sec_strip_leading_dot(const char *p) {
    while (p[0] == '.' && p[1] == '/') {
        p += 2;
    }
    return p;
}

utility_error_t utility_sec_path_check(const char *path, size_t path_len) {
    size_t i;
    size_t seg_start = 0U;

    if (!path || path_len == 0U) {
        return UTILITY_ERR_SEC_TRAVERSAL;
    }
    if (path_len >= UTILITY_MAX_PATH_LEN) {
        return UTILITY_ERR_SEC_TRAVERSAL;
    }

    /* Reject embedded NUL bytes within declared length */
    for (i = 0U; i < path_len; i++) {
        if (path[i] == '\0') {
            return UTILITY_ERR_SEC_TRAVERSAL;
        }
    }

    /* Reject absolute paths */
    if (path[0] == '/') {
        return UTILITY_ERR_SEC_TRAVERSAL;
    }

    /* Reject any '..' path component */
    for (i = 0U; i <= path_len; i++) {
        if (i == path_len || path[i] == '/') {
            size_t seg_len = i - seg_start;
            if (seg_len == 2U && path[seg_start] == '.' && path[seg_start + 1U] == '.') {
                return UTILITY_ERR_SEC_TRAVERSAL;
            }
            seg_start = i + 1U;
        }
    }

    return UTILITY_SUCCESS;
}

void utility_sec_symlink_init(utility_sec_symlink_table_t *tbl) {
    if (!tbl) {
        return;
    }
    memset(tbl, 0, sizeof(*tbl));
}

utility_error_t utility_sec_symlink_record(
    utility_sec_symlink_table_t *tbl,
    const char *link_path,
    const char *target
) {
    const char *clean;
    size_t clen;
    utility_error_t rc;

    if (!tbl || !link_path || !target) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    /* Link path itself must be confined */
    rc = utility_sec_path_check(link_path, strlen(link_path));
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    /* Reject symlink targets that escape via absolute path or '..' */
    if (target[0] == '/') {
        return UTILITY_ERR_SEC_SYMLINK_ESCAPE;
    }
    rc = utility_sec_path_check(target, strlen(target));
    if (rc != UTILITY_SUCCESS) {
        return UTILITY_ERR_SEC_SYMLINK_ESCAPE;
    }

    clean = sec_strip_leading_dot(link_path);
    clen = strlen(clean);
    while (clen > 0U && clean[clen - 1U] == '/') {
        clen--;
    }
    if (clen == 0U || clen >= UTILITY_SEC_PATH_CAP) {
        return UTILITY_ERR_SEC_SYMLINK_ESCAPE;
    }

    /* Fail closed if symlink tracking table is full */
    if (tbl->count >= UTILITY_SEC_MAX_SYMLINKS) {
        return UTILITY_ERR_SEC_SYMLINK_ESCAPE;
    }

    memcpy(tbl->paths[tbl->count], clean, clen);
    tbl->paths[tbl->count][clen] = '\0';
    tbl->count++;
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_symlink_check_entry(
    const utility_sec_symlink_table_t *tbl,
    const char *entry_path
) {
    const char *clean;
    size_t elen;
    size_t i;

    if (!tbl || !entry_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    clean = sec_strip_leading_dot(entry_path);
    elen = strlen(clean);

    for (i = 0U; i < tbl->count; i++) {
        size_t slen = strlen(tbl->paths[i]);
        if (slen == 0U || elen <= slen) {
            continue;
        }
        if (memcmp(clean, tbl->paths[i], slen) == 0 && clean[slen] == '/') {
            return UTILITY_ERR_SEC_SYMLINK_ESCAPE;
        }
    }
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * D. Codec & Network Resource Caps
 * ========================================================================== */

void utility_sec_codec_cap_defaults(utility_sec_codec_cap_t *cap) {
    if (!cap) {
        return;
    }
    cap->max_output_bytes = UTILITY_U64_C(0UL, 256UL * 1024UL * 1024UL); /* 256 MiB */
    cap->max_ratio        = 200U;                                        /* 200:1 */
    cap->max_window_bytes = UTILITY_U64_C(0UL, 64UL * 1024UL * 1024UL);  /* 64 MiB */
}

utility_error_t utility_sec_codec_check(
    const utility_sec_codec_cap_t *cap,
    uint64_t in_bytes,
    uint64_t out_bytes,
    uint64_t window_bytes
) {
    if (!cap) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (cap->max_output_bytes > 0U && out_bytes > cap->max_output_bytes) {
        return UTILITY_ERR_SEC_BOMB_CAP;
    }
    if (cap->max_window_bytes > 0U && window_bytes > cap->max_window_bytes) {
        return UTILITY_ERR_SEC_BOMB_CAP;
    }
    /* Apply ratio cap once output exceeds a 1 MiB minimum floor (tiny headers can legitimately exceed 200:1) */
    if (cap->max_ratio > 0U && out_bytes > (uint64_t)(1024UL * 1024UL)) {
        uint64_t max_allowed = 0U;
        uint64_t eff_in = (in_bytes > 0U) ? in_bytes : 1U;
        if (utility_sec_mul_u64(eff_in, (uint64_t)cap->max_ratio, &max_allowed) == UTILITY_SUCCESS) {
            if (out_bytes > max_allowed) {
                return UTILITY_ERR_SEC_BOMB_CAP;
            }
        }
    }
    return UTILITY_SUCCESS;
}

void utility_sec_http_limits_defaults(utility_sec_http_limits_t *lim) {
    if (!lim) {
        return;
    }
    lim->max_header_line_len = 8192U;
    lim->max_chunk_bytes     = UTILITY_U64_C(0UL, 64UL * 1024UL * 1024UL); /* 64 MiB */
    lim->max_redirects       = 5U;
}

utility_error_t utility_sec_http_check_line(
    const utility_sec_http_limits_t *lim,
    size_t line_len
) {
    if (!lim) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (line_len > lim->max_header_line_len) {
        return UTILITY_ERR_SEC_BOMB_CAP;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_http_check_chunk(
    const utility_sec_http_limits_t *lim,
    uint64_t chunk_len
) {
    if (!lim) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (chunk_len > lim->max_chunk_bytes) {
        return UTILITY_ERR_SEC_BOMB_CAP;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_sec_http_check_redirect(
    const utility_sec_http_limits_t *lim,
    uint32_t redirect_count
) {
    if (!lim) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (redirect_count > lim->max_redirects) {
        return UTILITY_ERR_SEC_BOMB_CAP;
    }
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * E. Kernel Credential Extraction Primitive (SO_PEERCRED / SO_PEERSEC)
 * ========================================================================== */

utility_error_t utility_sec_get_peercred(
    int sock_fd,
    utility_sec_peercred_t *out
) {
#if defined(__linux__) && defined(SO_PEERCRED)
    struct ucred cred;
    socklen_t clen = (socklen_t)sizeof(cred);

    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(out, 0, sizeof(*out));
    if (sock_fd < 0) {
        return UTILITY_ERR_SEC_PEERCRED;
    }

    memset(&cred, 0, sizeof(cred));
    if (getsockopt(sock_fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 ||
        clen != (socklen_t)sizeof(cred)) {
        return UTILITY_ERR_SEC_PEERCRED;
    }

    out->pid = (int32_t)cred.pid;
    out->uid = (uint32_t)cred.uid;
    out->gid = (uint32_t)cred.gid;

#ifdef SO_PEERSEC
    {
        socklen_t slen = (socklen_t)(sizeof(out->sec_label) - 1U);
        if (getsockopt(sock_fd, SOL_SOCKET, SO_PEERSEC, out->sec_label, &slen) == 0 && slen > 0U) {
            if ((size_t)slen >= sizeof(out->sec_label)) {
                slen = (socklen_t)(sizeof(out->sec_label) - 1U);
            }
            out->sec_label[slen] = '\0';
            out->has_sec_label = 1;
        }
    }
#endif
    return UTILITY_SUCCESS;
#else
    (void)sock_fd;
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(out, 0, sizeof(*out));
    return UTILITY_ERR_SEC_PEERCRED;
#endif
}
