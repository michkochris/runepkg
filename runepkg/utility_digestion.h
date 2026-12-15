/******************************************************************************
- Filename:    utility_digestion.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 streaming MD5 (RFC 1321) and SHA-256 (FIPS 180-4) digest engine for runepkg and arch-utils
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_DIGEST_H
#define UTILITY_DIGEST_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t      state[4];
    uint64_t      bit_count;
    unsigned char buf[64];
} utility_md5_ctx_t;

typedef struct {
    uint32_t      state[8];
    uint64_t      bit_count;
    unsigned char buf[64];
} utility_sha256_ctx_t;

/* Streaming MD5 API */
void utility_md5_init(utility_md5_ctx_t *ctx);
void utility_md5_update(utility_md5_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_md5_final(utility_md5_ctx_t *ctx, unsigned char out_digest[16]);

/* Streaming SHA-256 API */
void utility_sha256_init(utility_sha256_ctx_t *ctx);
void utility_sha256_update(utility_sha256_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_sha256_final(utility_sha256_ctx_t *ctx, unsigned char out_digest[32]);

/* Hex formatting and file/stream helpers */
void utility_digest_to_hex(const unsigned char *digest, size_t digest_len, char *out_hex);

utility_matter_status_t utility_digest_file_md5(const char *path, char out_hex[33]);
utility_matter_status_t utility_digest_file_sha256(const char *path, char out_hex[65]);

/*
 * Verifies a checksum manifest file ("<hex>  <path>\n") for MD5 (is_sha256 == 0)
 * or SHA-256 (is_sha256 != 0). Returns UTILITY_MATTER_OK if all entries match,
 * UTILITY_MATTER_ERR_CORRUPT if any mismatch occurs.
 */
utility_matter_status_t utility_digest_verify_manifest(
    const char *manifest_path,
    const char *base_dir,
    int         is_sha256,
    int        *out_checked,
    int        *out_failed
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_DIGEST_H */
