/******************************************************************************
- Filename:    utility_mlkem768.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 Pure ANSI C89 NIST FIPS 203 ML-KEM-768 Implementation
               - Parameters: k=3, n=256, q=3329, eta1=2, eta2=2, du=10, dv=4
               - Strict -std=c89 -Wpedantic -Werror -Wshadow -Wundef clean
               - Zero dynamic allocations, constant-time Montgomery/Barrett,
                 constant-time reciprocal Compress_d, FIPS 203 §7.2 modulus
                 validation, and Algorithm 18 constant-time implicit rejection.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_mlkem768.h"
#include "utility_keccak.h"

#define MLKEM_N        256U
#define MLKEM_Q        3329
#define MLKEM_K        3U
#define MLKEM_POLY_ENC 384U  /* 256 * 12 / 8 */
#define MLKEM_DU       10U
#define MLKEM_DV       4U
#define MLKEM_C1_BYTES (32U * MLKEM_DU * MLKEM_K) /* 960 */
#define MLKEM_C2_BYTES (32U * MLKEM_DV)           /* 128 */

#define MLKEM_MONT_R2  1353  /* 2^32 mod 3329 */
#define MLKEM_INV_F    1441  /* 128^-1 * 2^32 mod 3329 */

typedef struct {
    int16_t coeffs[MLKEM_N];
} mlkem_poly_t;

typedef struct {
    mlkem_poly_t vec[MLKEM_K];
} mlkem_polyvec_t;

/*
 * Precomputed zetas[i] = 17^(BitRev7(i)) * 2^16 mod 3329, centered in [-1664, 1664].
 */
static const int16_t g_mlkem_zetas[128] = {
    -1044,  -758,  -359, -1517,  1493,  1422,   287,   202,
     -171,   622,  1577,   182,   962, -1202, -1474,  1468,
      573, -1325,   264,   383,  -829,  1458, -1602,  -130,
     -681,  1017,   732,   608, -1542,   411,  -205, -1571,
     1223,   652,  -552,  1015, -1293,  1491,  -282, -1544,
      516,    -8,  -320,  -666, -1618, -1162,   126,  1469,
     -853,   -90,  -271,   830,   107, -1421,  -247,  -951,
     -398,   961, -1508,  -725,   448, -1065,   677, -1275,
    -1103,   430,   555,   843, -1251,   871,  1550,   105,
      422,   587,   177,  -235,  -291,  -460,  1574,  1653,
     -246,   778,  1159,  -147,  -777,  1483,  -602,  1119,
    -1590,   644,  -872,   349,   418,   329,  -156,   -75,
      817,  1097,   603,   610,  1322, -1285, -1465,   384,
    -1215,  -136,  1218, -1335,  -874,   220, -1187, -1659,
    -1185, -1530, -1278,   794, -1510,  -854,  -870,   478,
     -108,  -308,   996,   991,   958, -1460,  1522,  1628
};

/* ============================================================================
 * 1. Constant-Time Modular Arithmetic (Zero Secret-Dependent Branches)
 * ========================================================================== */

/* Montgomery reduction: returns a * 2^-16 mod 3329 in [-3328, 3328] */
static int16_t mlkem_mont_reduce(int32_t a) {
    /* 62209 == -3327 mod 2^16 == q^-1 mod 2^16 */
    uint16_t u = (uint16_t)(((uint32_t)a) * 62209UL);
    /* Sign-extend u to int32_t without implementation-defined narrowing casts */
    int32_t t = (int32_t)u - (int32_t)(((uint32_t)(u & 0x8000U)) << 1);
    int32_t diff = a - t * (int32_t)MLKEM_Q;
    /* diff is an exact multiple of 65536; signed / 65536 is exact & portable */
    return (int16_t)(diff / 65536L);
}

static int16_t mlkem_fqmul(int16_t a, int16_t b) {
    return mlkem_mont_reduce((int32_t)a * (int32_t)b);
}

/* Barrett reduction: returns representative of a mod 3329 in [-1664, 1664] */
static int16_t mlkem_barrett_reduce(int16_t a) {
    /* v = round(2^26 / 3329) = 20159; shift via positive offset avoids signed >> UB */
    int32_t x = (int32_t)20159L * (int32_t)a + 33554432L;
    int32_t t = (int32_t)(((uint32_t)(x + 1073741824L)) >> 26) - 16L;
    return (int16_t)((int32_t)a - t * (int32_t)MLKEM_Q);
}

/* Canonical reduction into [0, 3328] in strict constant time */
static uint16_t mlkem_canonical_q(int16_t a) {
    int32_t r = (int32_t)mlkem_barrett_reduce(a);
    uint32_t u = (uint32_t)(r + MLKEM_Q);
    uint32_t diff = u - (uint32_t)MLKEM_Q;
    uint32_t borrow = (diff >> 31) & 1U;
    uint32_t mask = 0U - borrow;
    return (uint16_t)(diff + ((uint32_t)MLKEM_Q & mask));
}

/*
 * Constant-time FIPS 203 Compress_d(x) = floor(((x << d) + 1664) / 3329) mod 2^d.
 * Uses exact reciprocal M = ceil(2^36 / 3329) = 20642679UL (verified exact
 * over all 0 <= x < 3329 for d in {1, 4, 10}) to avoid variable-latency div.
 */
static uint16_t mlkem_compress(uint16_t x, unsigned int d) {
    uint64_t num = (((uint64_t)x) << d) + (uint64_t)1664U;
    uint64_t qv = (num * (uint64_t)20642679UL) >> 36;
    return (uint16_t)(qv & ((((uint64_t)1U) << d) - (uint64_t)1U));
}

/* Constant-time FIPS 203 Decompress_d(y) = round((q / 2^d) * y) */
static int16_t mlkem_decompress(uint16_t y, unsigned int d) {
    uint32_t num = (uint32_t)y * (uint32_t)MLKEM_Q + (1UL << (d - 1U));
    return (int16_t)(num >> d);
}

/* Constant-time equality: returns 0 if equal, non-zero if different */
static unsigned char mlkem_ct_verify(
    const unsigned char *a,
    const unsigned char *b,
    size_t len
) {
    size_t i;
    unsigned char diff = 0U;
    for (i = 0; i < len; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff;
}

/* Constant-time conditional copy: if flag == 0 copy a, else copy b */
static void mlkem_ct_cmov(
    unsigned char *out,
    const unsigned char *a,
    const unsigned char *b,
    size_t len,
    unsigned char flag
) {
    /* Convert any non-zero flag to 0xFF, zero flag to 0x00 without branching */
    unsigned int nz = ((unsigned int)flag | (0U - (unsigned int)flag)) >> 31;
    unsigned char mask = (unsigned char)(0U - nz);
    size_t i;

    for (i = 0; i < len; i++) {
        out[i] = (unsigned char)((a[i] & (unsigned char)(~mask)) | (b[i] & mask));
    }
}

/* ============================================================================
 * 2. Number Theoretic Transform (NTT / InvNTT) & Basecase Multiplication
 * ========================================================================== */

static void mlkem_poly_ntt(mlkem_poly_t *r) {
    unsigned int len;
    unsigned int start;
    unsigned int j;
    unsigned int k = 1U;

    for (len = 128U; len >= 2U; len >>= 1) {
        for (start = 0U; start < MLKEM_N; start = j + len) {
            int16_t zeta = g_mlkem_zetas[k++];
            for (j = start; j < start + len; j++) {
                int16_t t = mlkem_fqmul(zeta, r->coeffs[j + len]);
                r->coeffs[j + len] = (int16_t)(r->coeffs[j] - t);
                r->coeffs[j] = (int16_t)(r->coeffs[j] + t);
            }
        }
    }
}

/* Inverse NTT: outputs coefficients scaled by Montgomery R (2^16 mod q) */
static void mlkem_poly_invntt_tomont(mlkem_poly_t *r) {
    unsigned int len;
    unsigned int start;
    unsigned int j;
    unsigned int k = 127U;

    for (len = 2U; len <= 128U; len <<= 1) {
        for (start = 0U; start < MLKEM_N; start = j + len) {
            int16_t zeta = g_mlkem_zetas[k--];
            for (j = start; j < start + len; j++) {
                int16_t t = r->coeffs[j];
                r->coeffs[j] = mlkem_barrett_reduce((int16_t)(t + r->coeffs[j + len]));
                r->coeffs[j + len] = (int16_t)(r->coeffs[j + len] - t);
                r->coeffs[j + len] = mlkem_fqmul(zeta, r->coeffs[j + len]);
            }
        }
    }

    for (j = 0U; j < MLKEM_N; j++) {
        r->coeffs[j] = mlkem_fqmul(r->coeffs[j], MLKEM_INV_F);
    }
}

static void mlkem_basemul_pair(
    int16_t r[2],
    const int16_t a[2],
    const int16_t b[2],
    int16_t zeta
) {
    int16_t r0 = mlkem_fqmul(a[1], b[1]);
    r0 = mlkem_fqmul(r0, zeta);
    r0 = (int16_t)(r0 + mlkem_fqmul(a[0], b[0]));

    r[0] = r0;
    r[1] = (int16_t)(mlkem_fqmul(a[0], b[1]) + mlkem_fqmul(a[1], b[0]));
}

/* Computes r = a * b * R^-1 in NTT domain */
static void mlkem_poly_basemul_mont(
    mlkem_poly_t *r,
    const mlkem_poly_t *a,
    const mlkem_poly_t *b
) {
    unsigned int i;
    for (i = 0U; i < 64U; i++) {
        mlkem_basemul_pair(
            &r->coeffs[4U * i],
            &a->coeffs[4U * i],
            &b->coeffs[4U * i],
            g_mlkem_zetas[64U + i]
        );
        mlkem_basemul_pair(
            &r->coeffs[4U * i + 2U],
            &a->coeffs[4U * i + 2U],
            &b->coeffs[4U * i + 2U],
            (int16_t)(-g_mlkem_zetas[64U + i])
        );
    }
}

static void mlkem_poly_tomont(mlkem_poly_t *r) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N; i++) {
        r->coeffs[i] = mlkem_fqmul(r->coeffs[i], MLKEM_MONT_R2);
    }
}

static void mlkem_poly_reduce(mlkem_poly_t *r) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N; i++) {
        r->coeffs[i] = mlkem_barrett_reduce(r->coeffs[i]);
    }
}

static void mlkem_poly_add(mlkem_poly_t *r, const mlkem_poly_t *a, const mlkem_poly_t *b) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N; i++) {
        r->coeffs[i] = (int16_t)(a->coeffs[i] + b->coeffs[i]);
    }
}

static void mlkem_poly_sub(mlkem_poly_t *r, const mlkem_poly_t *a, const mlkem_poly_t *b) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N; i++) {
        r->coeffs[i] = (int16_t)(a->coeffs[i] - b->coeffs[i]);
    }
}

/* Inner product of two NTT polyvecs: r = (a . b) * R^-1 */
static void mlkem_polyvec_basemul_acc(
    mlkem_poly_t *r,
    const mlkem_polyvec_t *a,
    const mlkem_polyvec_t *b
) {
    mlkem_poly_t t;
    unsigned int i;

    mlkem_poly_basemul_mont(r, &a->vec[0], &b->vec[0]);
    for (i = 1U; i < MLKEM_K; i++) {
        mlkem_poly_basemul_mont(&t, &a->vec[i], &b->vec[i]);
        mlkem_poly_add(r, r, &t);
    }
    mlkem_poly_reduce(r);
}

/* ============================================================================
 * 3. FIPS 203 Sampling (SampleNTT via SHAKE-128 & CBD_eta2 via SHAKE-256)
 * ========================================================================== */

/*
 * FIPS 203 Algorithm 7: SampleNTT(B) where B = rho || col || row (34 bytes).
 * Consumes incremental 3-byte pulls from stateful SHAKE-128 across 168-byte blocks.
 */
static void mlkem_sample_ntt(
    mlkem_poly_t *out,
    const unsigned char rho[32],
    unsigned char idx0,
    unsigned char idx1
) {
    utility_keccak_ctx_t xof;
    unsigned char seed[34];
    unsigned char buf[3];
    unsigned int j = 0U;

    memcpy(seed, rho, 32U);
    seed[32] = idx0;
    seed[33] = idx1;

    utility_shake128_init(&xof);
    utility_shake128_absorb(&xof, seed, 34U);
    utility_shake128_finalize(&xof);

    while (j < MLKEM_N) {
        uint16_t d1;
        uint16_t d2;

        utility_shake128_squeeze(&xof, buf, 3U);
        d1 = (uint16_t)((uint16_t)buf[0] | (((uint16_t)(buf[1] & 0x0FU)) << 8));
        d2 = (uint16_t)(((uint16_t)buf[1] >> 4) | (((uint16_t)buf[2]) << 4));

        if (d1 < (uint16_t)MLKEM_Q) {
            out->coeffs[j++] = (int16_t)d1;
        }
        if (d2 < (uint16_t)MLKEM_Q && j < MLKEM_N) {
            out->coeffs[j++] = (int16_t)d2;
        }
    }

    utility_keccak_zeroize(&xof, sizeof(xof));
    utility_keccak_zeroize(seed, sizeof(seed));
}

/* FIPS 203 Algorithm 8: SamplePolyCBD_2(PRF_2(sigma, nonce)) */
static void mlkem_sample_cbd2(
    mlkem_poly_t *out,
    const unsigned char sigma[32],
    unsigned char nonce
) {
    unsigned char input[33];
    unsigned char buf[128];
    unsigned int i;

    memcpy(input, sigma, 32U);
    input[32] = nonce;
    utility_shake256(input, 33U, buf, 128U);

    for (i = 0U; i < 64U; i++) {
        uint32_t t = ((uint32_t)buf[2U * i]) | (((uint32_t)buf[2U * i + 1U]) << 8);
        uint32_t d = (t & 0x5555UL) + ((t >> 1) & 0x5555UL);
        unsigned int j;
        for (j = 0U; j < 4U; j++) {
            int16_t a = (int16_t)((d >> (4U * j)) & 0x03UL);
            int16_t b = (int16_t)((d >> (4U * j + 2U)) & 0x03UL);
            out->coeffs[4U * i + j] = (int16_t)(a - b);
        }
    }

    utility_keccak_zeroize(input, sizeof(input));
    utility_keccak_zeroize(buf, sizeof(buf));
}

/* ============================================================================
 * 4. FIPS 203 ByteEncode / ByteDecode & Ciphertext Packing
 * ========================================================================== */

static void mlkem_poly_tobytes_12(unsigned char out[MLKEM_POLY_ENC], const mlkem_poly_t *a) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N / 2U; i++) {
        uint16_t t0 = mlkem_canonical_q(a->coeffs[2U * i]);
        uint16_t t1 = mlkem_canonical_q(a->coeffs[2U * i + 1U]);
        out[3U * i + 0U] = (unsigned char)(t0 & 0xFFU);
        out[3U * i + 1U] = (unsigned char)(((t0 >> 8) & 0x0FU) | ((t1 & 0x0FU) << 4));
        out[3U * i + 2U] = (unsigned char)((t1 >> 4) & 0xFFU);
    }
}

/*
 * FIPS 203 ByteDecode_12 with optional strict modulus bound validation (§7.2).
 * When check_mod != 0, returns -1 if any 12-bit coefficient >= 3329.
 */
static int mlkem_poly_frombytes_12(
    mlkem_poly_t *out,
    const unsigned char in[MLKEM_POLY_ENC],
    int check_mod
) {
    unsigned int i;
    uint16_t bad = 0U;

    for (i = 0U; i < MLKEM_N / 2U; i++) {
        uint16_t t0 = (uint16_t)((uint16_t)in[3U * i + 0U] |
                                 (((uint16_t)(in[3U * i + 1U] & 0x0FU)) << 8));
        uint16_t t1 = (uint16_t)(((uint16_t)in[3U * i + 1U] >> 4) |
                                 (((uint16_t)in[3U * i + 2U]) << 4));
        if (t0 >= (uint16_t)MLKEM_Q || t1 >= (uint16_t)MLKEM_Q) {
            bad = 1U;
        }
        out->coeffs[2U * i] = (int16_t)t0;
        out->coeffs[2U * i + 1U] = (int16_t)t1;
    }

    return (check_mod && bad) ? -1 : 0;
}

static void mlkem_poly_frommsg(mlkem_poly_t *out, const unsigned char msg[32]) {
    unsigned int i;
    unsigned int j;
    for (i = 0U; i < 32U; i++) {
        for (j = 0U; j < 8U; j++) {
            uint16_t bit = (uint16_t)((msg[i] >> j) & 1U);
            out->coeffs[8U * i + j] = mlkem_decompress(bit, 1U);
        }
    }
}

static void mlkem_poly_tomsg(unsigned char msg[32], const mlkem_poly_t *a) {
    unsigned int i;
    unsigned int j;
    for (i = 0U; i < 32U; i++) {
        unsigned char byte_val = 0U;
        for (j = 0U; j < 8U; j++) {
            uint16_t c = mlkem_canonical_q(a->coeffs[8U * i + j]);
            uint16_t bit = mlkem_compress(c, 1U);
            byte_val |= (unsigned char)(bit << j);
        }
        msg[i] = byte_val;
    }
}

/* Pack u vector with d_u = 10 bits per coefficient (3 * 320 = 960 bytes) */
static void mlkem_polyvec_compress_10(
    unsigned char out[MLKEM_C1_BYTES],
    const mlkem_polyvec_t *a
) {
    unsigned int i;
    unsigned int j;
    unsigned char *p = out;

    for (i = 0U; i < MLKEM_K; i++) {
        for (j = 0U; j < MLKEM_N / 4U; j++) {
            uint16_t t[4];
            unsigned int k;
            for (k = 0U; k < 4U; k++) {
                t[k] = mlkem_compress(mlkem_canonical_q(a->vec[i].coeffs[4U * j + k]), 10U);
            }
            p[0] = (unsigned char)(t[0] & 0xFFU);
            p[1] = (unsigned char)(((t[0] >> 8) & 0x03U) | ((t[1] & 0x3FU) << 2));
            p[2] = (unsigned char)(((t[1] >> 6) & 0x0FU) | ((t[2] & 0x0FU) << 4));
            p[3] = (unsigned char)(((t[2] >> 4) & 0x3FU) | ((t[3] & 0x03U) << 6));
            p[4] = (unsigned char)((t[3] >> 2) & 0xFFU);
            p += 5U;
        }
    }
}

static void mlkem_polyvec_decompress_10(
    mlkem_polyvec_t *out,
    const unsigned char in[MLKEM_C1_BYTES]
) {
    unsigned int i;
    unsigned int j;
    const unsigned char *p = in;

    for (i = 0U; i < MLKEM_K; i++) {
        for (j = 0U; j < MLKEM_N / 4U; j++) {
            uint16_t t[4];
            unsigned int k;
            t[0] = (uint16_t)((uint16_t)p[0] | (((uint16_t)(p[1] & 0x03U)) << 8));
            t[1] = (uint16_t)(((uint16_t)p[1] >> 2) | (((uint16_t)(p[2] & 0x0FU)) << 6));
            t[2] = (uint16_t)(((uint16_t)p[2] >> 4) | (((uint16_t)(p[3] & 0x3FU)) << 4));
            t[3] = (uint16_t)(((uint16_t)p[3] >> 6) | (((uint16_t)p[4]) << 2));
            for (k = 0U; k < 4U; k++) {
                out->vec[i].coeffs[4U * j + k] = mlkem_decompress(t[k], 10U);
            }
            p += 5U;
        }
    }
}

/* Pack v polynomial with d_v = 4 bits per coefficient (128 bytes) */
static void mlkem_poly_compress_4(
    unsigned char out[MLKEM_C2_BYTES],
    const mlkem_poly_t *a
) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N / 2U; i++) {
        uint16_t t0 = mlkem_compress(mlkem_canonical_q(a->coeffs[2U * i]), 4U);
        uint16_t t1 = mlkem_compress(mlkem_canonical_q(a->coeffs[2U * i + 1U]), 4U);
        out[i] = (unsigned char)((t0 & 0x0FU) | ((t1 & 0x0FU) << 4));
    }
}

static void mlkem_poly_decompress_4(
    mlkem_poly_t *out,
    const unsigned char in[MLKEM_C2_BYTES]
) {
    unsigned int i;
    for (i = 0U; i < MLKEM_N / 2U; i++) {
        out->coeffs[2U * i]      = mlkem_decompress((uint16_t)(in[i] & 0x0FU), 4U);
        out->coeffs[2U * i + 1U] = mlkem_decompress((uint16_t)((in[i] >> 4) & 0x0FU), 4U);
    }
}

/* ============================================================================
 * 5. FIPS 203 K-PKE (Algorithms 13, 14, 15)
 * ========================================================================== */

static void mlkem_kpke_keygen(
    unsigned char out_ek[UTILITY_MLKEM768_EK_BYTES],
    unsigned char out_dk_pke[MLKEM_K * MLKEM_POLY_ENC],
    const unsigned char d[32]
) {
    unsigned char d_k[33];
    unsigned char g_out[64];
    const unsigned char *rho = g_out;
    const unsigned char *sigma = g_out + 32;
    mlkem_polyvec_t a_row;
    mlkem_polyvec_t s_hat;
    mlkem_polyvec_t e_hat;
    mlkem_polyvec_t t_hat;
    unsigned int i;
    unsigned int j;
    unsigned char nonce = 0U;

    /* FIPS 203 Algorithm 13 step 1: (rho, sigma) = G(d || k) with k = 3 */
    memcpy(d_k, d, 32U);
    d_k[32] = (unsigned char)MLKEM_K;
    utility_sha3_512(d_k, 33U, g_out);

    for (i = 0U; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&s_hat.vec[i], sigma, nonce++);
    }
    for (i = 0U; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&e_hat.vec[i], sigma, nonce++);
    }
    for (i = 0U; i < MLKEM_K; i++) {
        mlkem_poly_ntt(&s_hat.vec[i]);
        mlkem_poly_reduce(&s_hat.vec[i]);
        mlkem_poly_ntt(&e_hat.vec[i]);
        mlkem_poly_reduce(&e_hat.vec[i]);
    }

    /* Generate A_hat row-by-row to minimize stack usage: A_hat[i][j] = SampleNTT(rho || j || i) */
    for (i = 0U; i < MLKEM_K; i++) {
        for (j = 0U; j < MLKEM_K; j++) {
            mlkem_sample_ntt(&a_row.vec[j], rho, (unsigned char)j, (unsigned char)i);
        }
        mlkem_polyvec_basemul_acc(&t_hat.vec[i], &a_row, &s_hat);
        mlkem_poly_tomont(&t_hat.vec[i]);
        mlkem_poly_add(&t_hat.vec[i], &t_hat.vec[i], &e_hat.vec[i]);
        mlkem_poly_reduce(&t_hat.vec[i]);
    }

    for (i = 0U; i < MLKEM_K; i++) {
        mlkem_poly_tobytes_12(out_ek + i * MLKEM_POLY_ENC, &t_hat.vec[i]);
        mlkem_poly_tobytes_12(out_dk_pke + i * MLKEM_POLY_ENC, &s_hat.vec[i]);
    }
    memcpy(out_ek + MLKEM_K * MLKEM_POLY_ENC, rho, 32U);

    utility_keccak_zeroize(d_k, sizeof(d_k));
    utility_keccak_zeroize(g_out, sizeof(g_out));
    utility_keccak_zeroize(&a_row, sizeof(a_row));
    utility_keccak_zeroize(&s_hat, sizeof(s_hat));
    utility_keccak_zeroize(&e_hat, sizeof(e_hat));
    utility_keccak_zeroize(&t_hat, sizeof(t_hat));
}

static int mlkem_kpke_encrypt(
    unsigned char out_ct[UTILITY_MLKEM768_CT_BYTES],
    const unsigned char ek[UTILITY_MLKEM768_EK_BYTES],
    const unsigned char msg[32],
    const unsigned char coins[32]
) {
    mlkem_polyvec_t t_hat;
    mlkem_polyvec_t y_hat;
    mlkem_polyvec_t a_t_row;
    mlkem_polyvec_t u;
    mlkem_poly_t e1;
    mlkem_poly_t e2;
    mlkem_poly_t mu;
    mlkem_poly_t v;
    const unsigned char *rho = ek + MLKEM_K * MLKEM_POLY_ENC;
    unsigned int i;
    unsigned int j;
    unsigned char nonce = 0U;

    /* FIPS 203 §7.2 encapsulation key modulus check */
    for (i = 0U; i < MLKEM_K; i++) {
        if (mlkem_poly_frombytes_12(&t_hat.vec[i], ek + i * MLKEM_POLY_ENC, 1) != 0) {
            utility_keccak_zeroize(&t_hat, sizeof(t_hat));
            return -1;
        }
    }

    for (i = 0U; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&y_hat.vec[i], coins, nonce++);
        mlkem_poly_ntt(&y_hat.vec[i]);
        mlkem_poly_reduce(&y_hat.vec[i]);
    }

    /* u[i] = InvNTT(A_hat^T[i] . y_hat) + e1[i], where A_hat^T[i][j] = SampleNTT(rho || i || j) */
    for (i = 0U; i < MLKEM_K; i++) {
        for (j = 0U; j < MLKEM_K; j++) {
            mlkem_sample_ntt(&a_t_row.vec[j], rho, (unsigned char)i, (unsigned char)j);
        }
        mlkem_polyvec_basemul_acc(&u.vec[i], &a_t_row, &y_hat);
        mlkem_poly_invntt_tomont(&u.vec[i]);
        mlkem_sample_cbd2(&e1, coins, nonce++);
        mlkem_poly_add(&u.vec[i], &u.vec[i], &e1);
        mlkem_poly_reduce(&u.vec[i]);
    }

    /* v = InvNTT(t_hat . y_hat) + e2 + Decompress_1(m) */
    mlkem_polyvec_basemul_acc(&v, &t_hat, &y_hat);
    mlkem_poly_invntt_tomont(&v);
    mlkem_sample_cbd2(&e2, coins, nonce);
    mlkem_poly_frommsg(&mu, msg);
    mlkem_poly_add(&v, &v, &e2);
    mlkem_poly_add(&v, &v, &mu);
    mlkem_poly_reduce(&v);

    mlkem_polyvec_compress_10(out_ct, &u);
    mlkem_poly_compress_4(out_ct + MLKEM_C1_BYTES, &v);

    utility_keccak_zeroize(&t_hat, sizeof(t_hat));
    utility_keccak_zeroize(&y_hat, sizeof(y_hat));
    utility_keccak_zeroize(&a_t_row, sizeof(a_t_row));
    utility_keccak_zeroize(&u, sizeof(u));
    utility_keccak_zeroize(&e1, sizeof(e1));
    utility_keccak_zeroize(&e2, sizeof(e2));
    utility_keccak_zeroize(&mu, sizeof(mu));
    utility_keccak_zeroize(&v, sizeof(v));
    return 0;
}

static void mlkem_kpke_decrypt(
    unsigned char out_msg[32],
    const unsigned char dk_pke[MLKEM_K * MLKEM_POLY_ENC],
    const unsigned char ct[UTILITY_MLKEM768_CT_BYTES]
) {
    mlkem_polyvec_t u;
    mlkem_polyvec_t s_hat;
    mlkem_poly_t v;
    mlkem_poly_t mp;
    unsigned int i;

    mlkem_polyvec_decompress_10(&u, ct);
    mlkem_poly_decompress_4(&v, ct + MLKEM_C1_BYTES);

    for (i = 0U; i < MLKEM_K; i++) {
        (void)mlkem_poly_frombytes_12(&s_hat.vec[i], dk_pke + i * MLKEM_POLY_ENC, 0);
        mlkem_poly_ntt(&u.vec[i]);
        mlkem_poly_reduce(&u.vec[i]);
    }

    mlkem_polyvec_basemul_acc(&mp, &s_hat, &u);
    mlkem_poly_invntt_tomont(&mp);
    mlkem_poly_sub(&mp, &v, &mp);
    mlkem_poly_reduce(&mp);
    mlkem_poly_tomsg(out_msg, &mp);

    utility_keccak_zeroize(&u, sizeof(u));
    utility_keccak_zeroize(&s_hat, sizeof(s_hat));
    utility_keccak_zeroize(&v, sizeof(v));
    utility_keccak_zeroize(&mp, sizeof(mp));
}

/* ============================================================================
 * 6. Public FIPS 203 ML-KEM-768 API (Algorithms 16, 17, 18, 19)
 * ========================================================================== */

int utility_mlkem768_keygen_internal(
    unsigned char out_ek[UTILITY_MLKEM768_EK_BYTES],
    unsigned char out_dk[UTILITY_MLKEM768_DK_BYTES],
    const unsigned char d[UTILITY_MLKEM768_SEED_BYTES],
    const unsigned char z[UTILITY_MLKEM768_SEED_BYTES]
) {
    const size_t dk_pke_len = (size_t)(MLKEM_K * MLKEM_POLY_ENC); /* 1152 */

    if (!out_ek || !out_dk || !d || !z) {
        return -1;
    }

    mlkem_kpke_keygen(out_ek, out_dk, d);
    /* dk = dk_pke (1152) || ek (1184) || H(ek) (32) || z (32) = 2400 bytes */
    memcpy(out_dk + dk_pke_len, out_ek, UTILITY_MLKEM768_EK_BYTES);
    utility_sha3_256(out_ek, UTILITY_MLKEM768_EK_BYTES,
                     out_dk + dk_pke_len + UTILITY_MLKEM768_EK_BYTES);
    memcpy(out_dk + dk_pke_len + UTILITY_MLKEM768_EK_BYTES + 32U, z, 32U);
    return 0;
}

int utility_mlkem768_keygen(
    unsigned char out_ek[UTILITY_MLKEM768_EK_BYTES],
    unsigned char out_dk[UTILITY_MLKEM768_DK_BYTES],
    const unsigned char rand64[64]
) {
    if (!rand64) {
        return -1;
    }
    return utility_mlkem768_keygen_internal(out_ek, out_dk, rand64, rand64 + 32);
}

int utility_mlkem768_encaps_internal(
    unsigned char out_ct[UTILITY_MLKEM768_CT_BYTES],
    unsigned char out_ss[UTILITY_MLKEM768_SS_BYTES],
    const unsigned char ek[UTILITY_MLKEM768_EK_BYTES],
    const unsigned char m[UTILITY_MLKEM768_SEED_BYTES]
) {
    unsigned char mh[64];
    unsigned char kr[64];
    int rc;

    if (!out_ct || !out_ss || !ek || !m) {
        return -1;
    }

    /* (K, r) = G(m || H(ek)) */
    memcpy(mh, m, 32U);
    utility_sha3_256(ek, UTILITY_MLKEM768_EK_BYTES, mh + 32);
    utility_sha3_512(mh, 64U, kr);

    rc = mlkem_kpke_encrypt(out_ct, ek, m, kr + 32);
    if (rc == 0) {
        memcpy(out_ss, kr, 32U);
    } else {
        utility_keccak_zeroize(out_ss, 32U);
    }

    utility_keccak_zeroize(mh, sizeof(mh));
    utility_keccak_zeroize(kr, sizeof(kr));
    return rc;
}

int utility_mlkem768_decaps(
    unsigned char out_ss[UTILITY_MLKEM768_SS_BYTES],
    const unsigned char ct[UTILITY_MLKEM768_CT_BYTES],
    const unsigned char dk[UTILITY_MLKEM768_DK_BYTES]
) {
    const size_t dk_pke_len = (size_t)(MLKEM_K * MLKEM_POLY_ENC); /* 1152 */
    const unsigned char *dk_pke;
    const unsigned char *ek_pke;
    const unsigned char *h;
    const unsigned char *z;
    unsigned char h_check[32];
    unsigned char m_prime[32];
    unsigned char mh[64];
    unsigned char kr[64];
    unsigned char k_bar[32];
    unsigned char ct_prime[UTILITY_MLKEM768_CT_BYTES];
    utility_keccak_ctx_t j_ctx;
    unsigned char diff;

    if (!out_ss || !ct || !dk) {
        return -1;
    }

    dk_pke = dk;
    ek_pke = dk + dk_pke_len;
    h      = dk + dk_pke_len + UTILITY_MLKEM768_EK_BYTES;
    z      = h + 32U;

    /* FIPS 203 §7.3 decapsulation key hash integrity check */
    utility_sha3_256(ek_pke, UTILITY_MLKEM768_EK_BYTES, h_check);
    if (mlkem_ct_verify(h_check, h, 32U) != 0U) {
        utility_keccak_zeroize(h_check, sizeof(h_check));
        return -1;
    }
    utility_keccak_zeroize(h_check, sizeof(h_check));

    /* 1. m' = K-PKE.Decrypt(dk_pke, ct) */
    mlkem_kpke_decrypt(m_prime, dk_pke, ct);

    /* 2. (K', r') = G(m' || h) */
    memcpy(mh, m_prime, 32U);
    memcpy(mh + 32, h, 32U);
    utility_sha3_512(mh, 64U, kr);

    /* 3. K_bar = J(z || ct) = SHAKE-256(z || ct, 32) */
    utility_shake256_init(&j_ctx);
    utility_shake256_absorb(&j_ctx, z, 32U);
    utility_shake256_absorb(&j_ctx, ct, UTILITY_MLKEM768_CT_BYTES);
    utility_shake256_squeeze(&j_ctx, k_bar, 32U);
    utility_keccak_zeroize(&j_ctx, sizeof(j_ctx));

    /* 4. ct' = K-PKE.Encrypt(ek_pke, m', r') */
    if (mlkem_kpke_encrypt(ct_prime, ek_pke, m_prime, kr + 32) != 0) {
        utility_keccak_zeroize(m_prime, sizeof(m_prime));
        utility_keccak_zeroize(mh, sizeof(mh));
        utility_keccak_zeroize(kr, sizeof(kr));
        utility_keccak_zeroize(k_bar, sizeof(k_bar));
        utility_keccak_zeroize(ct_prime, sizeof(ct_prime));
        return -1;
    }

    /* 5. Constant-time select: diff == 0 -> K', diff != 0 -> K_bar */
    diff = mlkem_ct_verify(ct, ct_prime, UTILITY_MLKEM768_CT_BYTES);
    mlkem_ct_cmov(out_ss, kr, k_bar, 32U, diff);

    utility_keccak_zeroize(m_prime, sizeof(m_prime));
    utility_keccak_zeroize(mh, sizeof(mh));
    utility_keccak_zeroize(kr, sizeof(kr));
    utility_keccak_zeroize(k_bar, sizeof(k_bar));
    utility_keccak_zeroize(ct_prime, sizeof(ct_prime));
    return 0;
}

int utility_mlkem768_selftest_math(void) {
    unsigned int x;
    mlkem_poly_t p;
    mlkem_poly_t orig;
    unsigned int i;

    /* 1. Verify Compress_d reciprocal matches exact integer rounding over all [0, 3328] */
    for (x = 0U; x < (unsigned int)MLKEM_Q; x++) {
        uint16_t exact1  = (uint16_t)((((uint32_t)x << 1) + 1664UL) / 3329UL) & 1U;
        uint16_t exact4  = (uint16_t)((((uint32_t)x << 4) + 1664UL) / 3329UL) & 15U;
        uint16_t exact10 = (uint16_t)((((uint32_t)x << 10) + 1664UL) / 3329UL) & 1023U;
        if (mlkem_compress((uint16_t)x, 1U) != exact1 ||
            mlkem_compress((uint16_t)x, 4U) != exact4 ||
            mlkem_compress((uint16_t)x, 10U) != exact10) {
            return -1;
        }
    }

    /* 2. Verify InvNTT(NTT(p)) * R^-1 == p mod q for deterministic polynomial */
    for (i = 0U; i < MLKEM_N; i++) {
        orig.coeffs[i] = (int16_t)((i * 137U + 42U) % (unsigned int)MLKEM_Q);
        p.coeffs[i] = orig.coeffs[i];
    }
    mlkem_poly_ntt(&p);
    mlkem_poly_invntt_tomont(&p);
    for (i = 0U; i < MLKEM_N; i++) {
        /* invntt_tomont outputs p * R mod q; multiply by R^-1 via mont_reduce */
        int16_t got = mlkem_mont_reduce((int32_t)p.coeffs[i]);
        if (mlkem_canonical_q(got) != (uint16_t)orig.coeffs[i]) {
            return -2;
        }
    }

    return 0;
}
