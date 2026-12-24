/******************************************************************************
- Filename:    utility_keccak.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 Pure ANSI C89 FIPS 202 Keccak-f[1600] Sponge Engine
               (SHA3-256, SHA3-512, SHAKE-128, SHAKE-256)
               Zero external dependencies, zero dynamic memory allocation,
               endian-neutral lane-wise absorb/squeeze with stateful XOF cursor.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_KECCAK_H
#define UTILITY_KECCAK_H

#include "utility_portable.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_SHA3_256_BYTES   32U
#define UTILITY_SHA3_512_BYTES   64U

#define UTILITY_SHA3_256_RATE    136U
#define UTILITY_SHA3_512_RATE    72U
#define UTILITY_SHAKE128_RATE    168U
#define UTILITY_SHAKE256_RATE    136U

typedef struct {
    uint64_t      state[25];
    size_t        rate;
    size_t        pos;
    unsigned char domain;
    int           finalized;
} utility_keccak_ctx_t;

/* Compiler-safe volatile secret memory scrub */
void utility_keccak_zeroize(void *ptr, size_t len);

/* Streaming SHA3-256 (rate 136, domain 0x06, output 32 bytes) */
void utility_sha3_256_init(utility_keccak_ctx_t *ctx);
void utility_sha3_256_update(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_sha3_256_final(utility_keccak_ctx_t *ctx, unsigned char out[32]);
void utility_sha3_256(const unsigned char *data, size_t len, unsigned char out[32]);

/* Streaming SHA3-512 (rate 72, domain 0x06, output 64 bytes) */
void utility_sha3_512_init(utility_keccak_ctx_t *ctx);
void utility_sha3_512_update(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_sha3_512_final(utility_keccak_ctx_t *ctx, unsigned char out[64]);
void utility_sha3_512(const unsigned char *data, size_t len, unsigned char out[64]);

/* Streaming SHAKE-128 XOF (rate 168, domain 0x1F, arbitrary stateful squeeze) */
void utility_shake128_init(utility_keccak_ctx_t *ctx);
void utility_shake128_absorb(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_shake128_finalize(utility_keccak_ctx_t *ctx);
void utility_shake128_squeeze(utility_keccak_ctx_t *ctx, unsigned char *out, size_t out_len);
void utility_shake128(const unsigned char *data, size_t len, unsigned char *out, size_t out_len);

/* Streaming SHAKE-256 XOF (rate 136, domain 0x1F, arbitrary stateful squeeze) */
void utility_shake256_init(utility_keccak_ctx_t *ctx);
void utility_shake256_absorb(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len);
void utility_shake256_finalize(utility_keccak_ctx_t *ctx);
void utility_shake256_squeeze(utility_keccak_ctx_t *ctx, unsigned char *out, size_t out_len);
void utility_shake256(const unsigned char *data, size_t len, unsigned char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_KECCAK_H */
