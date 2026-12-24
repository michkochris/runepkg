/******************************************************************************
- Filename:    utility_digest.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 MD5 (RFC 1321) and SHA-256 (FIPS 180-4) implementation with zero external crypto deps
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "utility_digestion.h"
#include "utility_rawmatter.h"

/* ============================================================================
 * MD5 (RFC 1321) — Pure ISO C89
 * ========================================================================== */

#define MD5_ROTL(x, n) (((x) << (n)) | ((x) >> (32U - (n))))

static const uint32_t g_md5_k[64] = {
    0xd76aa478U, 0xe8c7b756U, 0x242070dbU, 0xc1bdceeeU,
    0xf57c0fafU, 0x4787c62aU, 0xa8304613U, 0xfd469501U,
    0x698098d8U, 0x8b44f7afU, 0xffff5bb1U, 0x895cd7beU,
    0x6b901122U, 0xfd987193U, 0xa679438eU, 0x49b40821U,
    0xf61e2562U, 0xc040b340U, 0x265e5a51U, 0xe9b6c7aaU,
    0xd62f105dU, 0x02441453U, 0xd8a1e681U, 0xe7d3fbc8U,
    0x21e1cde6U, 0xc33707d6U, 0xf4d50d87U, 0x455a14edU,
    0xa9e3e905U, 0xfcefa3f8U, 0x676f02d9U, 0x8d2a4c8aU,
    0xfffa3942U, 0x8771f681U, 0x6d9d6122U, 0xfde5380cU,
    0xa4beea44U, 0x4bdecfa9U, 0xf6bb4b60U, 0xbebfbc70U,
    0x289b7ec6U, 0xeaa127faU, 0xd4ef3085U, 0x04881d05U,
    0xd9d4d039U, 0xe6db99e5U, 0x1fa27cf8U, 0xc4ac5665U,
    0xf4292244U, 0x432aff97U, 0xab9423a7U, 0xfc93a039U,
    0x655b59c3U, 0x8f0ccc92U, 0xffeff47dU, 0x85845dd1U,
    0x6fa87e4fU, 0xfe2ce6e0U, 0xa3014314U, 0x4e0811a1U,
    0xf7537e82U, 0xbd3af235U, 0x2ad7d2bbU, 0xeb86d391U
};

static const unsigned int g_md5_s[64] = {
    7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
    5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
    4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
    6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21
};

static void md5_transform(uint32_t state[4], const unsigned char block[64]) {
    uint32_t m[16];
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    unsigned int i;

    for (i = 0; i < 16; i++) {
        m[i] = ((uint32_t)block[i * 4]) |
               ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) |
               ((uint32_t)block[i * 4 + 3] << 24);
    }

    for (i = 0; i < 64; i++) {
        uint32_t f;
        unsigned int g;
        uint32_t tmp;

        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5U * i + 1U) % 16U;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3U * i + 5U) % 16U;
        } else {
            f = c ^ (b | (~d));
            g = (7U * i) % 16U;
        }

        tmp = d;
        d = c;
        c = b;
        b = b + MD5_ROTL(a + f + g_md5_k[i] + m[g], g_md5_s[i]);
        a = tmp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

void utility_md5_init(utility_md5_ctx_t *ctx) {
    if (!ctx) {
        return;
    }
    ctx->state[0]  = 0x67452301U;
    ctx->state[1]  = 0xefcdab89U;
    ctx->state[2]  = 0x98badcfeU;
    ctx->state[3]  = 0x10325476U;
    ctx->bit_count = 0;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void utility_md5_update(utility_md5_ctx_t *ctx, const unsigned char *data, size_t len) {
    size_t idx;
    size_t pos = 0;

    if (!ctx || (!data && len > 0)) {
        return;
    }

    idx = (size_t)((ctx->bit_count >> 3) & 63U);
    ctx->bit_count += (uint64_t)len << 3;

    if (idx > 0 && idx + len >= 64) {
        size_t take = 64 - idx;
        memcpy(ctx->buf + idx, data, take);
        md5_transform(ctx->state, ctx->buf);
        pos += take;
        idx = 0;
    }

    while (pos + 64 <= len) {
        md5_transform(ctx->state, data + pos);
        pos += 64;
    }

    if (pos < len) {
        memcpy(ctx->buf + idx, data + pos, len - pos);
    }
}

void utility_md5_final(utility_md5_ctx_t *ctx, unsigned char out_digest[16]) {
    unsigned char pad[64];
    unsigned char bits[8];
    uint64_t total_bits;
    size_t idx;
    size_t pad_len;
    unsigned int i;

    if (!ctx || !out_digest) {
        return;
    }

    total_bits = ctx->bit_count;
    for (i = 0; i < 8; i++) {
        bits[i] = (unsigned char)((total_bits >> (i * 8U)) & 0xFFU);
    }

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    idx = (size_t)((ctx->bit_count >> 3) & 63U);
    pad_len = (idx < 56) ? (56 - idx) : (120 - idx);

    utility_md5_update(ctx, pad, pad_len);
    utility_md5_update(ctx, bits, 8);

    for (i = 0; i < 4; i++) {
        out_digest[i * 4]     = (unsigned char)(ctx->state[i] & 0xFFU);
        out_digest[i * 4 + 1] = (unsigned char)((ctx->state[i] >> 8) & 0xFFU);
        out_digest[i * 4 + 2] = (unsigned char)((ctx->state[i] >> 16) & 0xFFU);
        out_digest[i * 4 + 3] = (unsigned char)((ctx->state[i] >> 24) & 0xFFU);
    }
}

/* ============================================================================
 * SHA-256 (FIPS 180-4) — Pure ISO C89
 * ========================================================================== */

#define SHA_ROTR(x, n) (((x) >> (n)) | ((x) << (32U - (n))))

static const uint32_t g_sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static void sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    unsigned int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = SHA_ROTR(w[i - 15], 7) ^ SHA_ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = SHA_ROTR(w[i - 2], 17) ^ SHA_ROTR(w[i - 2], 19)  ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];
    f = state[5];
    g = state[6];
    h = state[7];

    for (i = 0; i < 64; i++) {
        uint32_t S1  = SHA_ROTR(e, 6) ^ SHA_ROTR(e, 11) ^ SHA_ROTR(e, 25);
        uint32_t ch  = (e & f) ^ ((~e) & g);
        uint32_t t1  = h + S1 + ch + g_sha256_k[i] + w[i];
        uint32_t S0  = SHA_ROTR(a, 2) ^ SHA_ROTR(a, 13) ^ SHA_ROTR(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2  = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void utility_sha256_init(utility_sha256_ctx_t *ctx) {
    if (!ctx) {
        return;
    }
    ctx->state[0]  = 0x6a09e667U;
    ctx->state[1]  = 0xbb67ae85U;
    ctx->state[2]  = 0x3c6ef372U;
    ctx->state[3]  = 0xa54ff53aU;
    ctx->state[4]  = 0x510e527fU;
    ctx->state[5]  = 0x9b05688cU;
    ctx->state[6]  = 0x1f83d9abU;
    ctx->state[7]  = 0x5be0cd19U;
    ctx->bit_count = 0;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void utility_sha256_update(utility_sha256_ctx_t *ctx, const unsigned char *data, size_t len) {
    size_t idx;
    size_t pos = 0;

    if (!ctx || (!data && len > 0)) {
        return;
    }

    idx = (size_t)((ctx->bit_count >> 3) & 63U);
    ctx->bit_count += (uint64_t)len << 3;

    if (idx > 0 && idx + len >= 64) {
        size_t take = 64 - idx;
        memcpy(ctx->buf + idx, data, take);
        sha256_transform(ctx->state, ctx->buf);
        pos += take;
        idx = 0;
    }

    while (pos + 64 <= len) {
        sha256_transform(ctx->state, data + pos);
        pos += 64;
    }

    if (pos < len) {
        memcpy(ctx->buf + idx, data + pos, len - pos);
    }
}

void utility_sha256_final(utility_sha256_ctx_t *ctx, unsigned char out_digest[32]) {
    unsigned char pad[64];
    unsigned char bits[8];
    uint64_t total_bits;
    size_t idx;
    size_t pad_len;
    unsigned int i;

    if (!ctx || !out_digest) {
        return;
    }

    total_bits = ctx->bit_count;
    for (i = 0; i < 8; i++) {
        bits[7 - i] = (unsigned char)((total_bits >> (i * 8U)) & 0xFFU);
    }

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    idx = (size_t)((ctx->bit_count >> 3) & 63U);
    pad_len = (idx < 56) ? (56 - idx) : (120 - idx);

    utility_sha256_update(ctx, pad, pad_len);
    utility_sha256_update(ctx, bits, 8);

    for (i = 0; i < 8; i++) {
        out_digest[i * 4]     = (unsigned char)((ctx->state[i] >> 24) & 0xFFU);
        out_digest[i * 4 + 1] = (unsigned char)((ctx->state[i] >> 16) & 0xFFU);
        out_digest[i * 4 + 2] = (unsigned char)((ctx->state[i] >> 8) & 0xFFU);
        out_digest[i * 4 + 3] = (unsigned char)(ctx->state[i] & 0xFFU);
    }
}

/* ============================================================================
 * Hex Formatting & File Verification Helpers
 * ========================================================================== */

void utility_digest_to_hex(const unsigned char *digest, size_t digest_len, char *out_hex) {
    static const char hex_chars[] = "0123456789abcdef";
    size_t i;
    if (!digest || !out_hex) {
        return;
    }
    for (i = 0; i < digest_len; i++) {
        out_hex[i * 2]     = hex_chars[(digest[i] >> 4) & 0x0FU];
        out_hex[i * 2 + 1] = hex_chars[digest[i] & 0x0FU];
    }
    out_hex[digest_len * 2] = '\0';
}

utility_matter_status_t utility_digest_file_md5(const char *path, char out_hex[33]) {
    int fd;
    int close_fd = 1;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t in_ctx;
    utility_md5_ctx_t mctx;
    unsigned char chunk[UTILITY_RAW_CHUNK_SIZE];
    unsigned char digest[16];
    utility_matter_status_t st;

    if (!path || !out_hex) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    if (strcmp(path, "-") == 0) {
        fd = STDIN_FILENO;
        close_fd = 0;
    } else {
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            return utility_matter_errno_to_status(errno);
        }
    }

    utility_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, close_fd, 0);
    utility_md5_init(&mctx);

    for (;;) {
        size_t got = 0;
        st = utility_rawmatter_read(&in_s, chunk, sizeof(chunk), &got);
        if (st != UTILITY_MATTER_OK) {
            utility_rawmatter_close(&in_s);
            return st;
        }
        if (got == 0) {
            break;
        }
        utility_md5_update(&mctx, chunk, got);
    }

    utility_rawmatter_close(&in_s);
    utility_md5_final(&mctx, digest);
    utility_digest_to_hex(digest, 16, out_hex);
    return UTILITY_MATTER_OK;
}

utility_matter_status_t utility_digest_file_sha256(const char *path, char out_hex[65]) {
    int fd;
    int close_fd = 1;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t in_ctx;
    utility_sha256_ctx_t sctx;
    unsigned char chunk[UTILITY_RAW_CHUNK_SIZE];
    unsigned char digest[32];
    utility_matter_status_t st;

    if (!path || !out_hex) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    if (strcmp(path, "-") == 0) {
        fd = STDIN_FILENO;
        close_fd = 0;
    } else {
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            return utility_matter_errno_to_status(errno);
        }
    }

    utility_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, close_fd, 0);
    utility_sha256_init(&sctx);

    for (;;) {
        size_t got = 0;
        st = utility_rawmatter_read(&in_s, chunk, sizeof(chunk), &got);
        if (st != UTILITY_MATTER_OK) {
            utility_rawmatter_close(&in_s);
            return st;
        }
        if (got == 0) {
            break;
        }
        utility_sha256_update(&sctx, chunk, got);
    }

    utility_rawmatter_close(&in_s);
    utility_sha256_final(&sctx, digest);
    utility_digest_to_hex(digest, 32, out_hex);
    return UTILITY_MATTER_OK;
}

utility_matter_status_t utility_digest_verify_manifest(
    const char *manifest_path,
    const char *base_dir,
    int         is_sha256,
    int        *out_checked,
    int        *out_failed
) {
    FILE *fp;
    char line[PATH_MAX + 128];
    size_t hex_len = is_sha256 ? 64U : 32U;
    int checked = 0;
    int failed = 0;

    if (!manifest_path) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    fp = fopen(manifest_path, "r");
    if (!fp) {
        return utility_matter_errno_to_status(errno);
    }

    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        size_t len = strlen(line);
        const char *fname;
        char full_path[PATH_MAX];
        char actual_hex[65];
        char expected_hex[65];
        size_t i;
        utility_matter_status_t st;

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] == '#') {
            continue;
        }
        if (len <= hex_len + 1 || (line[hex_len] != ' ' && line[hex_len] != '\t')) {
            continue;
        }

        for (i = 0; i < hex_len; i++) {
            expected_hex[i] = (char)tolower((unsigned char)line[i]);
        }
        expected_hex[hex_len] = '\0';

        fname = line + hex_len;
        while (*fname == ' ' || *fname == '\t' || *fname == '*') {
            fname++;
        }
        if (*fname == '\0') {
            continue;
        }

        if (base_dir && base_dir[0] != '\0' && fname[0] != '/') {
            int n = snprintf(full_path, sizeof(full_path), "%s/%s", base_dir, fname);
            if (n < 0 || (size_t)n >= sizeof(full_path)) {
                failed++;
                continue;
            }
        } else {
            if (strlen(fname) >= sizeof(full_path)) {
                failed++;
                continue;
            }
            strcpy(full_path, fname);
        }

        checked++;
        if (is_sha256) {
            st = utility_digest_file_sha256(full_path, actual_hex);
        } else {
            st = utility_digest_file_md5(full_path, actual_hex);
        }

        if (st != UTILITY_MATTER_OK || strcmp(actual_hex, expected_hex) != 0) {
            failed++;
        }
    }

    fclose(fp);
    if (out_checked) {
        *out_checked = checked;
    }
    if (out_failed) {
        *out_failed = failed;
    }
    return (failed == 0) ? UTILITY_MATTER_OK : UTILITY_MATTER_ERR_CORRUPT;
}
