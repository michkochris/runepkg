/******************************************************************************
- Filename:    utility_keccak.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 Pure ANSI C89 FIPS 202 Keccak-f[1600] Sponge Engine
               - Strict -std=c89 -Wpedantic -Werror -Wshadow -Wundef clean
               - Zero dynamic allocations, zero external crypto libraries
               - Exact ^= padding for pos == rate - 1 edge case (0x86 / 0x9F)
               - Stateful incremental SHAKE-128/256 squeezing across rate blocks
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_keccak.h"

#define KECCAK_DOMAIN_SHA3  0x06U
#define KECCAK_DOMAIN_SHAKE 0x1FU

static const uint64_t g_keccak_rc[24] = {
    UTILITY_U64_C(0x00000000UL, 0x00000001UL),
    UTILITY_U64_C(0x00000000UL, 0x00008082UL),
    UTILITY_U64_C(0x80000000UL, 0x0000808AUL),
    UTILITY_U64_C(0x80000000UL, 0x80008000UL),
    UTILITY_U64_C(0x00000000UL, 0x0000808BUL),
    UTILITY_U64_C(0x00000000UL, 0x80000001UL),
    UTILITY_U64_C(0x80000000UL, 0x80008081UL),
    UTILITY_U64_C(0x80000000UL, 0x00008009UL),
    UTILITY_U64_C(0x00000000UL, 0x0000008AUL),
    UTILITY_U64_C(0x00000000UL, 0x00000088UL),
    UTILITY_U64_C(0x00000000UL, 0x80008009UL),
    UTILITY_U64_C(0x00000000UL, 0x8000000AUL),
    UTILITY_U64_C(0x00000000UL, 0x8000808BUL),
    UTILITY_U64_C(0x80000000UL, 0x0000008BUL),
    UTILITY_U64_C(0x80000000UL, 0x00008089UL),
    UTILITY_U64_C(0x80000000UL, 0x00008003UL),
    UTILITY_U64_C(0x80000000UL, 0x00008002UL),
    UTILITY_U64_C(0x80000000UL, 0x00000080UL),
    UTILITY_U64_C(0x00000000UL, 0x0000800AUL),
    UTILITY_U64_C(0x80000000UL, 0x8000000AUL),
    UTILITY_U64_C(0x80000000UL, 0x80008081UL),
    UTILITY_U64_C(0x80000000UL, 0x00008080UL),
    UTILITY_U64_C(0x00000000UL, 0x80000001UL),
    UTILITY_U64_C(0x80000000UL, 0x80008008UL)
};

static const unsigned int g_keccak_rotc[24] = {
    1U,  3U,  6U,  10U, 15U, 21U, 28U, 36U,
    45U, 55U, 2U,  14U, 27U, 41U, 56U, 8U,
    25U, 43U, 62U, 18U, 39U, 61U, 20U, 44U
};

static const unsigned int g_keccak_piln[24] = {
    10U, 7U,  11U, 17U, 18U, 3U,  5U,  16U,
    8U,  21U, 24U, 4U,  15U, 23U, 19U, 13U,
    12U, 2U,  20U, 14U, 22U, 9U,  6U,  1U
};

static uint64_t keccak_rotl64(uint64_t x, unsigned int s) {
    return (x << s) | (x >> (64U - s));
}

static void keccak_f1600(uint64_t st[25]) {
    uint64_t bc[5];
    uint64_t t;
    unsigned int round;
    unsigned int i;
    unsigned int j;

    for (round = 0; round < 24U; round++) {
        /* Theta */
        for (i = 0; i < 5U; i++) {
            bc[i] = st[i] ^ st[i + 5U] ^ st[i + 10U] ^ st[i + 15U] ^ st[i + 20U];
        }
        for (i = 0; i < 5U; i++) {
            t = bc[(i + 4U) % 5U] ^ keccak_rotl64(bc[(i + 1U) % 5U], 1U);
            for (j = 0; j < 25U; j += 5U) {
                st[j + i] ^= t;
            }
        }

        /* Rho + Pi */
        t = st[1];
        for (i = 0; i < 24U; i++) {
            unsigned int dst = g_keccak_piln[i];
            bc[0] = st[dst];
            st[dst] = keccak_rotl64(t, g_keccak_rotc[i]);
            t = bc[0];
        }

        /* Chi */
        for (j = 0; j < 25U; j += 5U) {
            for (i = 0; i < 5U; i++) {
                bc[i] = st[j + i];
            }
            for (i = 0; i < 5U; i++) {
                st[j + i] ^= (~bc[(i + 1U) % 5U]) & bc[(i + 2U) % 5U];
            }
        }

        /* Iota */
        st[0] ^= g_keccak_rc[round];
    }
}

void utility_keccak_zeroize(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0U) {
        *p++ = 0U;
        len--;
    }
}

static void keccak_sponge_init(utility_keccak_ctx_t *ctx, size_t rate, unsigned char domain) {
    if (!ctx) {
        return;
    }
    memset(ctx->state, 0, sizeof(ctx->state));
    ctx->rate = rate;
    ctx->pos = 0U;
    ctx->domain = domain;
    ctx->finalized = 0;
}

static void keccak_sponge_absorb(
    utility_keccak_ctx_t *ctx,
    const unsigned char *data,
    size_t len
) {
    size_t i;

    if (!ctx || !data || len == 0U || ctx->finalized || ctx->rate == 0U) {
        return;
    }

    for (i = 0; i < len; i++) {
        size_t lane = ctx->pos >> 3;
        unsigned int shift = (unsigned int)((ctx->pos & 7U) * 8U);
        ctx->state[lane] ^= ((uint64_t)data[i]) << shift;
        ctx->pos++;
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->state);
            ctx->pos = 0U;
        }
    }
}

static void keccak_sponge_finalize(utility_keccak_ctx_t *ctx) {
    size_t lane;
    unsigned int shift;
    size_t last;

    if (!ctx || ctx->finalized || ctx->rate == 0U) {
        return;
    }

    /*
     * Critical FIPS 202 pad10*1 rule:
     * Both the domain separator (0x06 or 0x1F) at ctx->pos and the closing
     * 0x80 bit at ctx->rate - 1 MUST be XORed (^=), never assigned (=), so
     * that when ctx->pos == ctx->rate - 1 both combine cleanly on that byte
     * (0x06 ^ 0x80 = 0x86, 0x1F ^ 0x80 = 0x9F).
     */
    lane = ctx->pos >> 3;
    shift = (unsigned int)((ctx->pos & 7U) * 8U);
    ctx->state[lane] ^= ((uint64_t)ctx->domain) << shift;

    last = ctx->rate - 1U;
    lane = last >> 3;
    shift = (unsigned int)((last & 7U) * 8U);
    ctx->state[lane] ^= ((uint64_t)0x80U) << shift;

    keccak_f1600(ctx->state);
    ctx->pos = 0U;
    ctx->finalized = 1;
}

static void keccak_sponge_squeeze(
    utility_keccak_ctx_t *ctx,
    unsigned char *out,
    size_t out_len
) {
    size_t i;

    if (!ctx || !out || out_len == 0U || ctx->rate == 0U) {
        return;
    }
    if (!ctx->finalized) {
        keccak_sponge_finalize(ctx);
    }

    for (i = 0; i < out_len; i++) {
        size_t lane;
        unsigned int shift;
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->state);
            ctx->pos = 0U;
        }
        lane = ctx->pos >> 3;
        shift = (unsigned int)((ctx->pos & 7U) * 8U);
        out[i] = (unsigned char)((ctx->state[lane] >> shift) & 0xFFU);
        ctx->pos++;
    }
}

/* --- SHA3-256 --- */

void utility_sha3_256_init(utility_keccak_ctx_t *ctx) {
    keccak_sponge_init(ctx, UTILITY_SHA3_256_RATE, KECCAK_DOMAIN_SHA3);
}

void utility_sha3_256_update(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len) {
    keccak_sponge_absorb(ctx, data, len);
}

void utility_sha3_256_final(utility_keccak_ctx_t *ctx, unsigned char out[32]) {
    if (!ctx || !out) {
        return;
    }
    keccak_sponge_finalize(ctx);
    keccak_sponge_squeeze(ctx, out, UTILITY_SHA3_256_BYTES);
    utility_keccak_zeroize(ctx, sizeof(*ctx));
}

void utility_sha3_256(const unsigned char *data, size_t len, unsigned char out[32]) {
    utility_keccak_ctx_t ctx;
    utility_sha3_256_init(&ctx);
    if (data && len > 0U) {
        utility_sha3_256_update(&ctx, data, len);
    }
    utility_sha3_256_final(&ctx, out);
}

/* --- SHA3-512 --- */

void utility_sha3_512_init(utility_keccak_ctx_t *ctx) {
    keccak_sponge_init(ctx, UTILITY_SHA3_512_RATE, KECCAK_DOMAIN_SHA3);
}

void utility_sha3_512_update(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len) {
    keccak_sponge_absorb(ctx, data, len);
}

void utility_sha3_512_final(utility_keccak_ctx_t *ctx, unsigned char out[64]) {
    if (!ctx || !out) {
        return;
    }
    keccak_sponge_finalize(ctx);
    keccak_sponge_squeeze(ctx, out, UTILITY_SHA3_512_BYTES);
    utility_keccak_zeroize(ctx, sizeof(*ctx));
}

void utility_sha3_512(const unsigned char *data, size_t len, unsigned char out[64]) {
    utility_keccak_ctx_t ctx;
    utility_sha3_512_init(&ctx);
    if (data && len > 0U) {
        utility_sha3_512_update(&ctx, data, len);
    }
    utility_sha3_512_final(&ctx, out);
}

/* --- SHAKE-128 --- */

void utility_shake128_init(utility_keccak_ctx_t *ctx) {
    keccak_sponge_init(ctx, UTILITY_SHAKE128_RATE, KECCAK_DOMAIN_SHAKE);
}

void utility_shake128_absorb(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len) {
    keccak_sponge_absorb(ctx, data, len);
}

void utility_shake128_finalize(utility_keccak_ctx_t *ctx) {
    keccak_sponge_finalize(ctx);
}

void utility_shake128_squeeze(utility_keccak_ctx_t *ctx, unsigned char *out, size_t out_len) {
    keccak_sponge_squeeze(ctx, out, out_len);
}

void utility_shake128(const unsigned char *data, size_t len, unsigned char *out, size_t out_len) {
    utility_keccak_ctx_t ctx;
    utility_shake128_init(&ctx);
    if (data && len > 0U) {
        utility_shake128_absorb(&ctx, data, len);
    }
    utility_shake128_squeeze(&ctx, out, out_len);
    utility_keccak_zeroize(&ctx, sizeof(ctx));
}

/* --- SHAKE-256 --- */

void utility_shake256_init(utility_keccak_ctx_t *ctx) {
    keccak_sponge_init(ctx, UTILITY_SHAKE256_RATE, KECCAK_DOMAIN_SHAKE);
}

void utility_shake256_absorb(utility_keccak_ctx_t *ctx, const unsigned char *data, size_t len) {
    keccak_sponge_absorb(ctx, data, len);
}

void utility_shake256_finalize(utility_keccak_ctx_t *ctx) {
    keccak_sponge_finalize(ctx);
}

void utility_shake256_squeeze(utility_keccak_ctx_t *ctx, unsigned char *out, size_t out_len) {
    keccak_sponge_squeeze(ctx, out, out_len);
}

void utility_shake256(const unsigned char *data, size_t len, unsigned char *out, size_t out_len) {
    utility_keccak_ctx_t ctx;
    utility_shake256_init(&ctx);
    if (data && len > 0U) {
        utility_shake256_absorb(&ctx, data, len);
    }
    utility_shake256_squeeze(&ctx, out, out_len);
    utility_keccak_zeroize(&ctx, sizeof(ctx));
}
