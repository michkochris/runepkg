/******************************************************************************
- Filename:    utility_tls13_hybrid.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 Pure ANSI C89 Drop-In Hybrid Post-Quantum TLS 1.3 Driver
               (RFC 8446 + RFC 10024 X25519MLKEM768 + NIST FIPS 203 ML-KEM-768)
               - Toggled via TLS_HYBRID=1 while utility_tls13.c stays untouched
               - RFC 10024 wire order: ML-KEM-768 ALWAYS FIRST, X25519 SECOND
                 * Client key_share 0x11EC: ek (1184) || x25519_pub (32) = 1216 B
                 * Server key_share 0x11EC: ct (1088) || x25519_pub (32) = 1120 B
                 * Shared secret Z: mlkem_ss (32) || x25519_ss (32) = 64 B IKM
               - Zero-HRR dual key_share offer (0x11EC + 0x001D) for seamless
                 interoperability with classical mirrors
               - Full RFC 8446 §4.1.3 / §4.4.1 HelloRetryRequest + cookie support
               - Zero external crypto libraries, strict -std=c89 -Wpedantic -Werror
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_tls13_hybrid.h"
#include "utility_digestion.h"
#include "utility_keccak.h"
#include "utility_mlkem768.h"

#include <sys/socket.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

/* --- Common Byte / Constant-Time Helpers --- */

static uint32_t tls_load_le32(const unsigned char *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void tls_store_le32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8) & 0xFFU);
    p[2] = (unsigned char)((v >> 16) & 0xFFU);
    p[3] = (unsigned char)((v >> 24) & 0xFFU);
}

static void tls_store_le64(unsigned char *p, uint64_t v) {
    tls_store_le32(p, (uint32_t)(v & 0xFFFFFFFFUL));
    tls_store_le32(p + 4, (uint32_t)(v >> 32));
}

static void tls_store_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)((v >> 24) & 0xFFU);
    p[1] = (unsigned char)((v >> 16) & 0xFFU);
    p[2] = (unsigned char)((v >> 8) & 0xFFU);
    p[3] = (unsigned char)(v & 0xFFU);
}

static void tls_store_be64(unsigned char *p, uint64_t v) {
    tls_store_be32(p, (uint32_t)(v >> 32));
    tls_store_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFUL));
}

static int tls_ct_memeq(const unsigned char *a, const unsigned char *b, size_t n) {
    size_t i;
    unsigned char diff = 0;
    for (i = 0; i < n; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return (diff == 0) ? 1 : 0;
}

static void tls_zeroize(void *ptr, size_t n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    size_t i;
    for (i = 0; i < n; i++) {
        p[i] = 0;
    }
}

/* ============================================================================
 * 1. RFC 2104 HMAC-SHA256 & RFC 5869 / 8446 HKDF-SHA256
 * ========================================================================== */

void utility_hmac_sha256(
    const unsigned char *key,
    size_t key_len,
    const unsigned char *data,
    size_t data_len,
    unsigned char out_mac[32]
) {
    unsigned char k_pad[64];
    unsigned char ipad[64];
    unsigned char opad[64];
    unsigned char inner[32];
    utility_sha256_ctx_t ctx;
    size_t i;

    memset(k_pad, 0, sizeof(k_pad));
    if (key && key_len > 64) {
        utility_sha256_init(&ctx);
        utility_sha256_update(&ctx, key, key_len);
        utility_sha256_final(&ctx, k_pad);
    } else if (key && key_len > 0) {
        memcpy(k_pad, key, key_len);
    }

    for (i = 0; i < 64; i++) {
        ipad[i] = (unsigned char)(k_pad[i] ^ 0x36U);
        opad[i] = (unsigned char)(k_pad[i] ^ 0x5CU);
    }

    utility_sha256_init(&ctx);
    utility_sha256_update(&ctx, ipad, 64);
    if (data && data_len > 0) {
        utility_sha256_update(&ctx, data, data_len);
    }
    utility_sha256_final(&ctx, inner);

    utility_sha256_init(&ctx);
    utility_sha256_update(&ctx, opad, 64);
    utility_sha256_update(&ctx, inner, 32);
    utility_sha256_final(&ctx, out_mac);

    tls_zeroize(k_pad, sizeof(k_pad));
    tls_zeroize(ipad, sizeof(ipad));
    tls_zeroize(opad, sizeof(opad));
    tls_zeroize(inner, sizeof(inner));
}

void utility_hkdf_extract(
    const unsigned char *salt,
    size_t salt_len,
    const unsigned char *ikm,
    size_t ikm_len,
    unsigned char out_prk[32]
) {
    static const unsigned char zero_salt[32] = { 0 };
    if (!salt || salt_len == 0) {
        utility_hmac_sha256(zero_salt, 32, ikm, ikm_len, out_prk);
    } else {
        utility_hmac_sha256(salt, salt_len, ikm, ikm_len, out_prk);
    }
}

utility_error_t utility_hkdf_expand(
    const unsigned char prk[32],
    const unsigned char *info,
    size_t info_len,
    unsigned char *out_okm,
    size_t out_len
) {
    unsigned char t[32];
    unsigned char buf[32 + 512 + 1];
    size_t pos = 0;
    unsigned char ctr = 1;

    if (!prk || !out_okm) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (out_len > 255U * 32U || info_len > 512U) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    while (pos < out_len) {
        size_t blen = 0;
        size_t take;
        if (ctr > 1) {
            memcpy(buf, t, 32);
            blen = 32;
        }
        if (info && info_len > 0) {
            memcpy(buf + blen, info, info_len);
            blen += info_len;
        }
        buf[blen++] = ctr;
        utility_hmac_sha256(prk, 32, buf, blen, t);

        take = out_len - pos;
        if (take > 32) {
            take = 32;
        }
        memcpy(out_okm + pos, t, take);
        pos += take;
        ctr++;
    }

    tls_zeroize(t, sizeof(t));
    tls_zeroize(buf, sizeof(buf));
    return UTILITY_SUCCESS;
}

utility_error_t utility_hkdf_expand_label(
    const unsigned char secret[32],
    const char *label,
    const unsigned char *context,
    size_t context_len,
    unsigned char *out,
    size_t out_len
) {
    unsigned char hkdf_label[512];
    size_t llen;
    size_t pos = 0;

    if (!secret || !label || !out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    llen = strlen(label);
    if (2 + 1 + 6 + llen + 1 + context_len > sizeof(hkdf_label) ||
        6 + llen > 255 || context_len > 255) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    hkdf_label[pos++] = (unsigned char)((out_len >> 8) & 0xFFU);
    hkdf_label[pos++] = (unsigned char)(out_len & 0xFFU);
    hkdf_label[pos++] = (unsigned char)(6 + llen);
    memcpy(hkdf_label + pos, "tls13 ", 6);
    pos += 6;
    memcpy(hkdf_label + pos, label, llen);
    pos += llen;
    hkdf_label[pos++] = (unsigned char)context_len;
    if (context && context_len > 0) {
        memcpy(hkdf_label + pos, context, context_len);
        pos += context_len;
    }

    return utility_hkdf_expand(secret, hkdf_label, pos, out, out_len);
}

/* ============================================================================
 * 2. RFC 7748 X25519 (Constant-Time 16-Limb Radix-2^16 Field Arithmetic)
 * ========================================================================== */

typedef int64_t tls_fe[16];

static void fe_set(tls_fe o, int64_t v) {
    int i;
    o[0] = v;
    for (i = 1; i < 16; i++) {
        o[i] = 0;
    }
}

static void fe_unpack(tls_fe o, const unsigned char n[32]) {
    int i;
    for (i = 0; i < 16; i++) {
        o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7FFF;
}

static void fe_carry(tls_fe o) {
    int i;
    int64_t c;
    for (i = 0; i < 16; i++) {
        o[i] += (int64_t)65536;
        c = o[i] >> 16;
        if (i < 15) {
            o[i + 1] += c - 1;
        } else {
            o[0] += (c - 1) * 38;
        }
        o[i] -= c * 65536;
    }
}

static void fe_sel(tls_fe p, tls_fe q, int b) {
    int64_t t;
    int64_t c = ~(int64_t)(b - 1);
    int i;
    for (i = 0; i < 16; i++) {
        t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void fe_pack(unsigned char o[32], const tls_fe n) {
    int i;
    int j;
    int b;
    tls_fe m;
    tls_fe t;

    for (i = 0; i < 16; i++) {
        t[i] = n[i];
    }
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xFFED;
        for (i = 1; i < 15; i++) {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xFFFF;
        fe_sel(t, m, 1 - b);
    }
    for (i = 0; i < 16; i++) {
        o[2 * i] = (unsigned char)(t[i] & 0xFF);
        o[2 * i + 1] = (unsigned char)((t[i] >> 8) & 0xFF);
    }
}

static void fe_add(tls_fe o, const tls_fe a, const tls_fe b) {
    int i;
    for (i = 0; i < 16; i++) {
        o[i] = a[i] + b[i];
    }
}

static void fe_sub(tls_fe o, const tls_fe a, const tls_fe b) {
    int i;
    for (i = 0; i < 16; i++) {
        o[i] = a[i] - b[i];
    }
}

static void fe_mul(tls_fe o, const tls_fe a, const tls_fe b) {
    int64_t t[31];
    int i;
    int j;

    for (i = 0; i < 31; i++) {
        t[i] = 0;
    }
    for (i = 0; i < 16; i++) {
        for (j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (i = 0; i < 15; i++) {
        t[i] += 38 * t[i + 16];
    }
    for (i = 0; i < 16; i++) {
        o[i] = t[i];
    }
    fe_carry(o);
    fe_carry(o);
}

static void fe_sq(tls_fe o, const tls_fe a) {
    fe_mul(o, a, a);
}

static void fe_inv(tls_fe o, const tls_fe i_val) {
    tls_fe c;
    int a;
    int j;
    for (j = 0; j < 16; j++) {
        c[j] = i_val[j];
    }
    for (a = 253; a >= 0; a--) {
        fe_sq(c, c);
        if (a != 2 && a != 4) {
            fe_mul(c, c, i_val);
        }
    }
    for (j = 0; j < 16; j++) {
        o[j] = c[j];
    }
}

void utility_x25519(
    unsigned char out_shared[32],
    const unsigned char scalar[32],
    const unsigned char u_coord[32]
) {
    static const tls_fe fe_121665 = {
        0xDB41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    unsigned char z[32];
    tls_fe x;
    tls_fe a;
    tls_fe b;
    tls_fe c;
    tls_fe d;
    tls_fe e;
    tls_fe f;
    int i;

    memcpy(z, scalar, 32);
    z[0] &= 248;
    z[31] &= 127;
    z[31] |= 64;

    fe_unpack(x, u_coord);
    fe_set(a, 1);
    fe_set(c, 0);
    fe_set(d, 1);
    for (i = 0; i < 16; i++) {
        b[i] = x[i];
    }

    for (i = 254; i >= 0; i--) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        fe_sel(a, b, r);
        fe_sel(c, d, r);
        fe_add(e, a, c);
        fe_sub(a, a, c);
        fe_add(c, b, d);
        fe_sub(b, b, d);
        fe_sq(d, e);
        fe_sq(f, a);
        fe_mul(a, c, a);
        fe_mul(c, b, e);
        fe_add(e, a, c);
        fe_sub(a, a, c);
        fe_sq(b, a);
        fe_sub(c, d, f);
        fe_mul(a, c, fe_121665);
        fe_add(a, a, d);
        fe_mul(c, c, a);
        fe_mul(a, d, f);
        fe_mul(d, b, x);
        fe_sq(b, e);
        fe_sel(a, b, r);
        fe_sel(c, d, r);
    }

    fe_inv(c, c);
    fe_mul(a, a, c);
    fe_pack(out_shared, a);
    tls_zeroize(z, sizeof(z));
}

void utility_x25519_public_key(
    unsigned char out_pub[32],
    const unsigned char priv[32]
) {
    static const unsigned char basepoint[32] = { 9 };
    utility_x25519(out_pub, priv, basepoint);
}

/* ============================================================================
 * 3. RFC 8439 ChaCha20-Poly1305 AEAD
 * ========================================================================== */

static uint32_t rotl32(uint32_t v, int n) {
    return (v << n) | (v >> (32 - n));
}

#define CHACHA_QR(a, b, c, d) \
    do { \
        (a) += (b); (d) ^= (a); (d) = rotl32((d), 16); \
        (c) += (d); (b) ^= (c); (b) = rotl32((b), 12); \
        (a) += (b); (d) ^= (a); (d) = rotl32((d), 8);  \
        (c) += (d); (b) ^= (c); (b) = rotl32((b), 7);  \
    } while (0)

static void chacha20_block(
    const unsigned char key[32],
    uint32_t counter,
    const unsigned char nonce[12],
    unsigned char out[64]
) {
    uint32_t st[16];
    uint32_t x[16];
    int i;

    st[0]  = 0x61707865UL;
    st[1]  = 0x3320646EUL;
    st[2]  = 0x79622D32UL;
    st[3]  = 0x6B206574UL;
    for (i = 0; i < 8; i++) {
        st[4 + i] = tls_load_le32(key + i * 4);
    }
    st[12] = counter;
    st[13] = tls_load_le32(nonce);
    st[14] = tls_load_le32(nonce + 4);
    st[15] = tls_load_le32(nonce + 8);

    memcpy(x, st, sizeof(st));
    for (i = 0; i < 10; i++) {
        CHACHA_QR(x[0], x[4], x[8],  x[12]);
        CHACHA_QR(x[1], x[5], x[9],  x[13]);
        CHACHA_QR(x[2], x[6], x[10], x[14]);
        CHACHA_QR(x[3], x[7], x[11], x[15]);
        CHACHA_QR(x[0], x[5], x[10], x[15]);
        CHACHA_QR(x[1], x[6], x[11], x[12]);
        CHACHA_QR(x[2], x[7], x[8],  x[13]);
        CHACHA_QR(x[3], x[4], x[9],  x[14]);
    }
    for (i = 0; i < 16; i++) {
        tls_store_le32(out + i * 4, x[i] + st[i]);
    }
}

static void chacha20_xor(
    const unsigned char key[32],
    uint32_t counter,
    const unsigned char nonce[12],
    const unsigned char *in,
    unsigned char *out,
    size_t len
) {
    unsigned char blk[64];
    size_t off = 0;
    while (off < len) {
        size_t take = len - off;
        size_t i;
        if (take > 64) {
            take = 64;
        }
        chacha20_block(key, counter++, nonce, blk);
        for (i = 0; i < take; i++) {
            out[off + i] = (unsigned char)(in[off + i] ^ blk[i]);
        }
        off += take;
    }
    tls_zeroize(blk, sizeof(blk));
}

typedef struct {
    uint32_t r[5];
    uint32_t h[5];
    uint32_t pad[4];
    unsigned char buf[16];
    size_t leftover;
} tls_poly1305_t;

static void poly1305_init(tls_poly1305_t *st, const unsigned char key[32]) {
    memset(st, 0, sizeof(*st));
    st->r[0] = (tls_load_le32(key + 0)) & 0x3FFFFFFUL;
    st->r[1] = (tls_load_le32(key + 3) >> 2) & 0x3FFFF03UL;
    st->r[2] = (tls_load_le32(key + 6) >> 4) & 0x3FFC0FFUL;
    st->r[3] = (tls_load_le32(key + 9) >> 6) & 0x3F03FFFUL;
    st->r[4] = (tls_load_le32(key + 12) >> 8) & 0x00FFFFFUL;

    st->pad[0] = tls_load_le32(key + 16);
    st->pad[1] = tls_load_le32(key + 20);
    st->pad[2] = tls_load_le32(key + 24);
    st->pad[3] = tls_load_le32(key + 28);
}

static void poly1305_blocks(tls_poly1305_t *st, const unsigned char *m, size_t bytes, int is_final) {
    uint32_t hibit = is_final ? 0UL : (1UL << 24);
    uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    uint32_t s1 = r1 * 5U, s2 = r2 * 5U, s3 = r3 * 5U, s4 = r4 * 5U;
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

    while (bytes >= 16) {
        uint64_t d0, d1, d2, d3, d4;
        uint32_t c;

        h0 += (tls_load_le32(m + 0)) & 0x3FFFFFFUL;
        h1 += (tls_load_le32(m + 3) >> 2) & 0x3FFFFFFUL;
        h2 += (tls_load_le32(m + 6) >> 4) & 0x3FFFFFFUL;
        h3 += (tls_load_le32(m + 9) >> 6) & 0x3FFFFFFUL;
        h4 += (tls_load_le32(m + 12) >> 8) | hibit;

        d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3FFFFFFUL; d1 += c;
        c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3FFFFFFUL; d2 += c;
        c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3FFFFFFUL; d3 += c;
        c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3FFFFFFUL; d4 += c;
        c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3FFFFFFUL; h0 += c * 5U;
        c = h0 >> 26; h0 &= 0x3FFFFFFUL; h1 += c;

        m += 16;
        bytes -= 16;
    }

    st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly1305_update(tls_poly1305_t *st, const unsigned char *m, size_t bytes) {
    if (st->leftover > 0) {
        size_t want = 16 - st->leftover;
        if (want > bytes) {
            want = bytes;
        }
        memcpy(st->buf + st->leftover, m, want);
        bytes -= want;
        m += want;
        st->leftover += want;
        if (st->leftover < 16) {
            return;
        }
        poly1305_blocks(st, st->buf, 16, 0);
        st->leftover = 0;
    }
    if (bytes >= 16) {
        size_t want = bytes & ~(size_t)15;
        poly1305_blocks(st, m, want, 0);
        m += want;
        bytes -= want;
    }
    if (bytes > 0) {
        memcpy(st->buf, m, bytes);
        st->leftover = bytes;
    }
}

static void poly1305_final(tls_poly1305_t *st, unsigned char mac[16]) {
    uint32_t h0, h1, h2, h3, h4, c;
    uint32_t g0, g1, g2, g3, g4;
    uint32_t mask;
    uint64_t f;

    if (st->leftover > 0) {
        size_t i = st->leftover;
        st->buf[i++] = 1;
        while (i < 16) {
            st->buf[i++] = 0;
        }
        poly1305_blocks(st, st->buf, 16, 1);
    }

    h0 = st->h[0]; h1 = st->h[1]; h2 = st->h[2]; h3 = st->h[3]; h4 = st->h[4];
    c = h1 >> 26; h1 &= 0x3FFFFFFUL; h2 += c;
    c = h2 >> 26; h2 &= 0x3FFFFFFUL; h3 += c;
    c = h3 >> 26; h3 &= 0x3FFFFFFUL; h4 += c;
    c = h4 >> 26; h4 &= 0x3FFFFFFUL; h0 += c * 5U;
    c = h0 >> 26; h0 &= 0x3FFFFFFUL; h1 += c;

    g0 = h0 + 5U; c = g0 >> 26; g0 &= 0x3FFFFFFUL;
    g1 = h1 + c;  c = g1 >> 26; g1 &= 0x3FFFFFFUL;
    g2 = h2 + c;  c = g2 >> 26; g2 &= 0x3FFFFFFUL;
    g3 = h3 + c;  c = g3 >> 26; g3 &= 0x3FFFFFFUL;
    g4 = h4 + c - (1UL << 26);

    mask = (g4 >> 31) - 1UL;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    h0 = ((h0) | (h1 << 26)) & 0xFFFFFFFFUL;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xFFFFFFFFUL;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xFFFFFFFFUL;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xFFFFFFFFUL;

    f = (uint64_t)h0 + st->pad[0]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + st->pad[1] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + st->pad[2] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + st->pad[3] + (f >> 32); h3 = (uint32_t)f;

    tls_store_le32(mac + 0, h0);
    tls_store_le32(mac + 4, h1);
    tls_store_le32(mac + 8, h2);
    tls_store_le32(mac + 12, h3);
    tls_zeroize(st, sizeof(*st));
}

static void chacha20_poly1305_mac(
    const unsigned char key[32],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    unsigned char tag[16]
) {
    static const unsigned char zeros[16] = { 0 };
    unsigned char otk[64];
    unsigned char lens[16];
    tls_poly1305_t poly;

    chacha20_block(key, 0, nonce, otk);
    poly1305_init(&poly, otk);
    if (aad && aad_len > 0) {
        poly1305_update(&poly, aad, aad_len);
        if ((aad_len & 15U) != 0) {
            poly1305_update(&poly, zeros, 16U - (aad_len & 15U));
        }
    }
    if (ct && ct_len > 0) {
        poly1305_update(&poly, ct, ct_len);
        if ((ct_len & 15U) != 0) {
            poly1305_update(&poly, zeros, 16U - (ct_len & 15U));
        }
    }
    tls_store_le64(lens, (uint64_t)aad_len);
    tls_store_le64(lens + 8, (uint64_t)ct_len);
    poly1305_update(&poly, lens, 16);
    poly1305_final(&poly, tag);
    tls_zeroize(otk, sizeof(otk));
}

void utility_chacha20_poly1305_seal(
    const unsigned char key[32],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *pt,
    size_t pt_len,
    unsigned char *ct,
    unsigned char tag[16]
) {
    if (pt_len > 0) {
        chacha20_xor(key, 1, nonce, pt, ct, pt_len);
    }
    chacha20_poly1305_mac(key, nonce, aad, aad_len, ct, pt_len, tag);
}

int utility_chacha20_poly1305_open(
    const unsigned char key[32],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    const unsigned char tag[16],
    unsigned char *pt
) {
    unsigned char expected[16];
    chacha20_poly1305_mac(key, nonce, aad, aad_len, ct, ct_len, expected);
    if (!tls_ct_memeq(expected, tag, 16)) {
        tls_zeroize(expected, sizeof(expected));
        return -1;
    }
    tls_zeroize(expected, sizeof(expected));
    if (ct_len > 0) {
        chacha20_xor(key, 1, nonce, ct, pt, ct_len);
    }
    return 0;
}

/* ============================================================================
 * 4. NIST SP 800-38D AES-128-GCM AEAD
 * ========================================================================== */

static const unsigned char g_aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static unsigned char aes_xtime(unsigned char x) {
    return (unsigned char)((x << 1) ^ (((x >> 7) & 1U) * 0x1BU));
}

static void aes128_expand_key(const unsigned char key[16], unsigned char rk[176]) {
    static const unsigned char rcon[10] = {
        0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36
    };
    int i;
    memcpy(rk, key, 16);
    for (i = 4; i < 44; i++) {
        unsigned char t[4];
        memcpy(t, rk + (i - 1) * 4, 4);
        if ((i & 3) == 0) {
            unsigned char tmp = t[0];
            t[0] = (unsigned char)(g_aes_sbox[t[1]] ^ rcon[(i >> 2) - 1]);
            t[1] = g_aes_sbox[t[2]];
            t[2] = g_aes_sbox[t[3]];
            t[3] = g_aes_sbox[tmp];
        }
        rk[i * 4 + 0] = (unsigned char)(rk[(i - 4) * 4 + 0] ^ t[0]);
        rk[i * 4 + 1] = (unsigned char)(rk[(i - 4) * 4 + 1] ^ t[1]);
        rk[i * 4 + 2] = (unsigned char)(rk[(i - 4) * 4 + 2] ^ t[2]);
        rk[i * 4 + 3] = (unsigned char)(rk[(i - 4) * 4 + 3] ^ t[3]);
    }
}

static void aes128_encrypt_block(const unsigned char rk[176], const unsigned char in[16], unsigned char out[16]) {
    unsigned char s[16];
    int r;
    int i;

    for (i = 0; i < 16; i++) {
        s[i] = (unsigned char)(in[i] ^ rk[i]);
    }
    for (r = 1; r <= 10; r++) {
        unsigned char t[16];
        for (i = 0; i < 16; i++) {
            s[i] = g_aes_sbox[s[i]];
        }
        t[0]  = s[0];  t[1]  = s[5];  t[2]  = s[10]; t[3]  = s[15];
        t[4]  = s[4];  t[5]  = s[9];  t[6]  = s[14]; t[7]  = s[3];
        t[8]  = s[8];  t[9]  = s[13]; t[10] = s[2];  t[11] = s[7];
        t[12] = s[12]; t[13] = s[1];  t[14] = s[6];  t[15] = s[11];

        if (r < 10) {
            for (i = 0; i < 4; i++) {
                unsigned char a0 = t[i * 4 + 0];
                unsigned char a1 = t[i * 4 + 1];
                unsigned char a2 = t[i * 4 + 2];
                unsigned char a3 = t[i * 4 + 3];
                unsigned char xr = (unsigned char)(a0 ^ a1 ^ a2 ^ a3);
                s[i * 4 + 0] = (unsigned char)(a0 ^ xr ^ aes_xtime((unsigned char)(a0 ^ a1)));
                s[i * 4 + 1] = (unsigned char)(a1 ^ xr ^ aes_xtime((unsigned char)(a1 ^ a2)));
                s[i * 4 + 2] = (unsigned char)(a2 ^ xr ^ aes_xtime((unsigned char)(a2 ^ a3)));
                s[i * 4 + 3] = (unsigned char)(a3 ^ xr ^ aes_xtime((unsigned char)(a3 ^ a0)));
            }
        } else {
            memcpy(s, t, 16);
        }
        for (i = 0; i < 16; i++) {
            s[i] ^= rk[r * 16 + i];
        }
    }
    memcpy(out, s, 16);
}

static void gcm_gf_mul(unsigned char x[16], const unsigned char h[16]) {
    unsigned char z[16];
    unsigned char v[16];
    int i;
    int j;

    memset(z, 0, 16);
    memcpy(v, h, 16);

    for (i = 0; i < 128; i++) {
        unsigned char bit = (unsigned char)((x[i >> 3] >> (7 - (i & 7))) & 1U);
        unsigned char mask = (unsigned char)(0U - bit);
        unsigned char lsb;
        for (j = 0; j < 16; j++) {
            z[j] ^= (unsigned char)(v[j] & mask);
        }
        lsb = (unsigned char)(v[15] & 1U);
        for (j = 15; j > 0; j--) {
            v[j] = (unsigned char)((v[j] >> 1) | ((v[j - 1] & 1U) << 7));
        }
        v[0] = (unsigned char)(v[0] >> 1);
        v[0] ^= (unsigned char)((0U - lsb) & 0xE1U);
    }
    memcpy(x, z, 16);
}

static void gcm_ghash_update(unsigned char y[16], const unsigned char h[16], const unsigned char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t take = len - off;
        size_t i;
        if (take > 16) {
            take = 16;
        }
        for (i = 0; i < take; i++) {
            y[i] ^= data[off + i];
        }
        gcm_gf_mul(y, h);
        off += take;
    }
}

static void gcm_gctr(
    const unsigned char rk[176],
    const unsigned char nonce[12],
    uint32_t init_ctr,
    const unsigned char *in,
    unsigned char *out,
    size_t len
) {
    unsigned char cb[16];
    unsigned char ks[16];
    size_t off = 0;

    memcpy(cb, nonce, 12);
    while (off < len) {
        size_t take = len - off;
        size_t i;
        if (take > 16) {
            take = 16;
        }
        tls_store_be32(cb + 12, init_ctr++);
        aes128_encrypt_block(rk, cb, ks);
        for (i = 0; i < take; i++) {
            out[off + i] = (unsigned char)(in[off + i] ^ ks[i]);
        }
        off += take;
    }
    tls_zeroize(ks, sizeof(ks));
}

static void gcm_compute_tag(
    const unsigned char rk[176],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    unsigned char tag[16]
) {
    static const unsigned char zero_blk[16] = { 0 };
    unsigned char h[16];
    unsigned char y[16];
    unsigned char j0[16];
    unsigned char s0[16];
    unsigned char lens[16];
    int i;

    aes128_encrypt_block(rk, zero_blk, h);
    memset(y, 0, 16);
    if (aad && aad_len > 0) {
        gcm_ghash_update(y, h, aad, aad_len);
    }
    if (ct && ct_len > 0) {
        gcm_ghash_update(y, h, ct, ct_len);
    }
    tls_store_be64(lens, (uint64_t)aad_len * 8U);
    tls_store_be64(lens + 8, (uint64_t)ct_len * 8U);
    gcm_ghash_update(y, h, lens, 16);

    memcpy(j0, nonce, 12);
    tls_store_be32(j0 + 12, 1U);
    aes128_encrypt_block(rk, j0, s0);
    for (i = 0; i < 16; i++) {
        tag[i] = (unsigned char)(y[i] ^ s0[i]);
    }
    tls_zeroize(h, sizeof(h));
    tls_zeroize(s0, sizeof(s0));
}

void utility_aes128_gcm_seal(
    const unsigned char key[16],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *pt,
    size_t pt_len,
    unsigned char *ct,
    unsigned char tag[16]
) {
    unsigned char rk[176];
    aes128_expand_key(key, rk);
    if (pt_len > 0) {
        gcm_gctr(rk, nonce, 2U, pt, ct, pt_len);
    }
    gcm_compute_tag(rk, nonce, aad, aad_len, ct, pt_len, tag);
    tls_zeroize(rk, sizeof(rk));
}

int utility_aes128_gcm_open(
    const unsigned char key[16],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    const unsigned char tag[16],
    unsigned char *pt
) {
    unsigned char rk[176];
    unsigned char expected[16];
    aes128_expand_key(key, rk);
    gcm_compute_tag(rk, nonce, aad, aad_len, ct, ct_len, expected);
    if (!tls_ct_memeq(expected, tag, 16)) {
        tls_zeroize(rk, sizeof(rk));
        tls_zeroize(expected, sizeof(expected));
        return -1;
    }
    if (ct_len > 0) {
        gcm_gctr(rk, nonce, 2U, ct, pt, ct_len);
    }
    tls_zeroize(rk, sizeof(rk));
    tls_zeroize(expected, sizeof(expected));
    return 0;
}

/* ============================================================================
 * 5. RFC 8446 + RFC 10024 Hybrid TLS 1.3 Record Layer & Handshake FSM
 * ========================================================================== */

#define TLS_REC_CHANGE_CIPHER_SPEC 20
#define TLS_REC_ALERT              21
#define TLS_REC_HANDSHAKE          22
#define TLS_REC_APPLICATION_DATA   23

#define TLS_HS_CLIENT_HELLO         1
#define TLS_HS_SERVER_HELLO         2
#define TLS_HS_NEW_SESSION_TICKET   4
#define TLS_HS_ENCRYPTED_EXTENSIONS 8
#define TLS_HS_CERTIFICATE         11
#define TLS_HS_CERTIFICATE_VERIFY  15
#define TLS_HS_FINISHED            20
#define TLS_HS_MESSAGE_HASH       254

#define TLS_CS_AES_128_GCM_SHA256       0x1301U
#define TLS_CS_CHACHA20_POLY1305_SHA256 0x1303U

#define TLS_EXT_SNI                 0x0000U
#define TLS_EXT_SUPPORTED_GROUPS    0x000AU
#define TLS_EXT_SIG_ALGS            0x000DU
#define TLS_EXT_ALPN                0x0010U
#define TLS_EXT_SUPPORTED_VERSIONS  0x002BU
#define TLS_EXT_COOKIE              0x002CU
#define TLS_EXT_KEY_SHARE           0x0033U

#define TLS_HYBRID_CLIENT_KEX_LEN   (UTILITY_MLKEM768_EK_BYTES + 32U) /* 1216 = 0x04C0 */
#define TLS_HYBRID_SERVER_KEX_LEN   (UTILITY_MLKEM768_CT_BYTES + 32U) /* 1120 = 0x0460 */
#define TLS_MAX_COOKIE_LEN          512U

#define TLS_MAX_PLAINTEXT 16384U
#define TLS_MAX_RECORD    (16384U + 256U + 5U)

/* RFC 8446 Section 4.1.3 HelloRetryRequest sentinel ServerHello.random */
static const unsigned char g_tls_hrr_magic[32] = {
    0xCFU, 0x21U, 0xADU, 0x74U, 0xE5U, 0x9AU, 0x61U, 0x11U,
    0xBEU, 0x1DU, 0x8CU, 0x02U, 0x1EU, 0x65U, 0xB8U, 0x91U,
    0xC2U, 0xA2U, 0x11U, 0x16U, 0x7AU, 0xBBU, 0x8CU, 0x5EU,
    0x07U, 0x9EU, 0x09U, 0xE2U, 0xC8U, 0xA8U, 0x33U, 0x9CU
};

static uint16_t g_tls_last_group  = 0U;
static uint16_t g_tls_last_cipher = 0U;
static int      g_tls_last_hrr    = 0;

uint16_t utility_tls13_hybrid_last_group(void) {
    return g_tls_last_group;
}

uint16_t utility_tls13_hybrid_last_cipher(void) {
    return g_tls_last_cipher;
}

int utility_tls13_hybrid_last_hrr(void) {
    return g_tls_last_hrr;
}

typedef struct {
    int           fd;
    uint16_t      cipher_suite;
    uint16_t      negotiated_group;
    unsigned char c_key[32];
    unsigned char c_iv[12];
    uint64_t      c_seq;
    unsigned char s_key[32];
    unsigned char s_iv[12];
    uint64_t      s_seq;
    int           tx_encrypted;
    int           rx_encrypted;

    /* Buffered decrypted application data */
    unsigned char app_buf[TLS_MAX_PLAINTEXT + 256U];
    size_t        app_pos;
    size_t        app_len;

    /* Partial incoming wire record buffer for non-blocking reads */
    unsigned char rx_raw[TLS_MAX_RECORD];
    size_t        rx_raw_len;
    int           eof;
} tls13_ctx_t;

typedef struct {
    int           is_hrr;
    uint16_t      cipher_suite;
    uint16_t      group;
    unsigned char mlkem_ct[UTILITY_MLKEM768_CT_BYTES];
    unsigned char srv_x25519_pub[32];
    unsigned char cookie[TLS_MAX_COOKIE_LEN];
    size_t        cookie_len;
    size_t        hs_total_len;
} tls_sh_parsed_t;

static int tls_urandom(unsigned char *out, size_t len) {
    int fd;
    size_t got = 0;

    fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    while (got < len) {
        ssize_t n = read(fd, out + got, len - got);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return -1;
        }
        if (n == 0) {
            close(fd);
            return -1;
        }
        got += (size_t)n;
    }
    close(fd);
    return 0;
}

static int tls_poll_fd(int fd, short events, int timeout_ms) {
    struct pollfd pfd;
    int rc;

    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    do {
        rc = poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);

    if (rc <= 0 || (pfd.revents & (POLLERR | POLLNVAL))) {
        return -1;
    }
    return 0;
}

static utility_error_t tls_send_all(int fd, const unsigned char *buf, size_t len, int timeout_ms) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (tls_poll_fd(fd, POLLOUT, timeout_ms) != 0) {
                return UTILITY_ERR_NET;
            }
            continue;
        }
        return UTILITY_ERR_NET;
    }
    return UTILITY_SUCCESS;
}

static utility_error_t tls_recv_exact(int fd, unsigned char *buf, size_t len, int timeout_ms) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n > 0) {
            got += (size_t)n;
            continue;
        }
        if (n == 0) {
            return UTILITY_ERR_TRUNCATED;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (tls_poll_fd(fd, POLLIN, timeout_ms) != 0) {
                return UTILITY_ERR_NET;
            }
            continue;
        }
        return UTILITY_ERR_NET;
    }
    return UTILITY_SUCCESS;
}

static void tls_build_nonce(const unsigned char iv[12], uint64_t seq, unsigned char out[12]) {
    unsigned char seq_be[8];
    int i;
    memcpy(out, iv, 12);
    tls_store_be64(seq_be, seq);
    for (i = 0; i < 8; i++) {
        out[4 + i] ^= seq_be[i];
    }
}

static utility_error_t tls_derive_traffic_keys(
    uint16_t cipher_suite,
    const unsigned char secret[32],
    unsigned char out_key[32],
    unsigned char out_iv[12]
) {
    size_t klen = (cipher_suite == TLS_CS_CHACHA20_POLY1305_SHA256) ? 32U : 16U;
    utility_error_t rc;

    memset(out_key, 0, 32);
    rc = utility_hkdf_expand_label(secret, "key", NULL, 0, out_key, klen);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    return utility_hkdf_expand_label(secret, "iv", NULL, 0, out_iv, 12);
}

static utility_error_t tls_send_record(
    tls13_ctx_t *ctx,
    unsigned char content_type,
    const unsigned char *payload,
    size_t len,
    int timeout_ms
) {
    unsigned char rec[TLS_MAX_RECORD];

    if (len > TLS_MAX_PLAINTEXT) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (!ctx->tx_encrypted) {
        rec[0] = content_type;
        rec[1] = 0x03;
        rec[2] = 0x01;
        rec[3] = (unsigned char)((len >> 8) & 0xFFU);
        rec[4] = (unsigned char)(len & 0xFFU);
        if (len > 0) {
            memcpy(rec + 5, payload, len);
        }
        return tls_send_all(ctx->fd, rec, 5 + len, timeout_ms);
    } else {
        unsigned char inner[TLS_MAX_PLAINTEXT + 1U];
        unsigned char nonce[12];
        size_t ct_len = len + 1U;
        size_t total_len = ct_len + 16U;

        if (len > 0) {
            memcpy(inner, payload, len);
        }
        inner[len] = content_type;

        rec[0] = TLS_REC_APPLICATION_DATA;
        rec[1] = 0x03;
        rec[2] = 0x03;
        rec[3] = (unsigned char)((total_len >> 8) & 0xFFU);
        rec[4] = (unsigned char)(total_len & 0xFFU);

        tls_build_nonce(ctx->c_iv, ctx->c_seq, nonce);
        if (ctx->cipher_suite == TLS_CS_CHACHA20_POLY1305_SHA256) {
            utility_chacha20_poly1305_seal(
                ctx->c_key, nonce, rec, 5, inner, ct_len, rec + 5, rec + 5 + ct_len
            );
        } else {
            utility_aes128_gcm_seal(
                ctx->c_key, nonce, rec, 5, inner, ct_len, rec + 5, rec + 5 + ct_len
            );
        }
        ctx->c_seq++;
        tls_zeroize(inner, ct_len);
        return tls_send_all(ctx->fd, rec, 5 + total_len, timeout_ms);
    }
}

static utility_error_t tls_decrypt_record(
    tls13_ctx_t *ctx,
    const unsigned char hdr[5],
    const unsigned char *body,
    size_t body_len,
    unsigned char *out_type,
    unsigned char *out_pt,
    size_t *out_pt_len
) {
    unsigned char nonce[12];
    size_t ct_len;
    size_t end;
    int ok;

    if (body_len < 17U || body_len > TLS_MAX_PLAINTEXT + 256U) {
        return UTILITY_ERR_PROTOCOL;
    }
    ct_len = body_len - 16U;
    tls_build_nonce(ctx->s_iv, ctx->s_seq, nonce);

    if (ctx->cipher_suite == TLS_CS_CHACHA20_POLY1305_SHA256) {
        ok = utility_chacha20_poly1305_open(
            ctx->s_key, nonce, hdr, 5, body, ct_len, body + ct_len, out_pt
        );
    } else {
        ok = utility_aes128_gcm_open(
            ctx->s_key, nonce, hdr, 5, body, ct_len, body + ct_len, out_pt
        );
    }
    if (ok != 0) {
        return UTILITY_ERR_CHECKSUM;
    }
    ctx->s_seq++;

    /* Strip trailing zero padding per RFC 8446 Section 5.4 */
    end = ct_len;
    while (end > 0 && out_pt[end - 1] == 0) {
        end--;
    }
    if (end == 0) {
        return UTILITY_ERR_PROTOCOL;
    }
    *out_type = out_pt[end - 1];
    *out_pt_len = end - 1;
    return UTILITY_SUCCESS;
}

static utility_error_t tls_recv_record_blocking(
    tls13_ctx_t *ctx,
    unsigned char *out_type,
    unsigned char *out_buf,
    size_t *out_len,
    int timeout_ms
) {
    unsigned char hdr[5];
    unsigned char raw[TLS_MAX_RECORD];
    size_t rlen;
    utility_error_t rc;

    for (;;) {
        rc = tls_recv_exact(ctx->fd, hdr, 5, timeout_ms);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        rlen = ((size_t)hdr[3] << 8) | (size_t)hdr[4];
        if (rlen > TLS_MAX_PLAINTEXT + 256U) {
            return UTILITY_ERR_PROTOCOL;
        }
        if (rlen > 0) {
            rc = tls_recv_exact(ctx->fd, raw, rlen, timeout_ms);
            if (rc != UTILITY_SUCCESS) {
                return rc;
            }
        }
        /* Ignore middlebox compatibility ChangeCipherSpec records */
        if (hdr[0] == TLS_REC_CHANGE_CIPHER_SPEC) {
            continue;
        }
        if (!ctx->rx_encrypted) {
            *out_type = hdr[0];
            if (rlen > 0) {
                memcpy(out_buf, raw, rlen);
            }
            *out_len = rlen;
            return UTILITY_SUCCESS;
        }
        if (hdr[0] == TLS_REC_ALERT) {
            *out_type = TLS_REC_ALERT;
            if (rlen > 0) {
                memcpy(out_buf, raw, rlen);
            }
            *out_len = rlen;
            return UTILITY_SUCCESS;
        }
        if (hdr[0] != TLS_REC_APPLICATION_DATA) {
            return UTILITY_ERR_PROTOCOL;
        }
        return tls_decrypt_record(ctx, hdr, raw, rlen, out_type, out_buf, out_len);
    }
}

size_t utility_tls13_hybrid_format_client_hello(
    unsigned char *out,
    size_t cap,
    const char *sni_host,
    const unsigned char client_random[32],
    const unsigned char session_id[32],
    const unsigned char mlkem_ek[UTILITY_MLKEM768_EK_BYTES],
    const unsigned char x25519_pub[32],
    uint16_t offer_group,
    const unsigned char *cookie,
    size_t cookie_len
) {
    size_t pos = 0;
    size_t ext_len_pos;
    size_t ext_start;
    size_t sni_len = sni_host ? strlen(sni_host) : 0;
    size_t shares_len = 0;
    int include_hybrid = (offer_group == 0U || offer_group == UTILITY_TLS_GROUP_X25519MLKEM768);
    int include_x25519 = (offer_group == 0U || offer_group == UTILITY_TLS_GROUP_X25519);

    if (!out || !client_random || !x25519_pub) {
        return 0;
    }
    if (include_hybrid && !mlkem_ek) {
        return 0;
    }
    if (!include_hybrid && !include_x25519) {
        return 0;
    }
    if (cookie_len > TLS_MAX_COOKIE_LEN) {
        return 0;
    }

    if (include_hybrid) {
        shares_len += 4U + TLS_HYBRID_CLIENT_KEX_LEN;
    }
    if (include_x25519) {
        shares_len += 4U + 32U;
    }

    /* Conservative capacity check (headers + SNI + cookie + key_shares + extensions) */
    if (cap < 256U + sni_len + cookie_len + shares_len) {
        return 0;
    }

    /* Handshake header (patched at the end) */
    out[pos++] = TLS_HS_CLIENT_HELLO;
    out[pos++] = 0;
    out[pos++] = 0;
    out[pos++] = 0;

    /* Legacy version TLS 1.2 (0x0303) */
    out[pos++] = 0x03;
    out[pos++] = 0x03;

    /* Client Random (32 bytes) */
    memcpy(out + pos, client_random, 32);
    pos += 32;

    /* Legacy Session ID (32 bytes for RFC 8446 middlebox compatibility) */
    if (session_id) {
        out[pos++] = 32;
        memcpy(out + pos, session_id, 32);
        pos += 32;
    } else {
        out[pos++] = 0;
    }

    /* Cipher Suites: ChaCha20-Poly1305 (0x1303), AES-128-GCM (0x1301) */
    out[pos++] = 0x00;
    out[pos++] = 0x04;
    out[pos++] = 0x13; out[pos++] = 0x03;
    out[pos++] = 0x13; out[pos++] = 0x01;

    /* Legacy Compression Methods: null only */
    out[pos++] = 0x01;
    out[pos++] = 0x00;

    /* Extensions length placeholder */
    ext_len_pos = pos;
    pos += 2;
    ext_start = pos;

    /* 1. SNI (extension 0x0000) */
    if (sni_len > 0 && sni_len < 250U) {
        size_t list_len = sni_len + 3U;
        size_t ext_len = list_len + 2U;
        out[pos++] = 0x00; out[pos++] = 0x00;
        out[pos++] = (unsigned char)(ext_len >> 8);
        out[pos++] = (unsigned char)(ext_len & 0xFFU);
        out[pos++] = (unsigned char)(list_len >> 8);
        out[pos++] = (unsigned char)(list_len & 0xFFU);
        out[pos++] = 0x00; /* host_name */
        out[pos++] = (unsigned char)(sni_len >> 8);
        out[pos++] = (unsigned char)(sni_len & 0xFFU);
        memcpy(out + pos, sni_host, sni_len);
        pos += sni_len;
    }

    /* 2. supported_versions (0x002B): TLS 1.3 (0x0304) */
    out[pos++] = 0x00; out[pos++] = 0x2B;
    out[pos++] = 0x00; out[pos++] = 0x03;
    out[pos++] = 0x02;
    out[pos++] = 0x03; out[pos++] = 0x04;

    /* 3. supported_groups (0x000A): X25519MLKEM768 (0x11EC) FIRST, then x25519 (0x001D) */
    out[pos++] = 0x00; out[pos++] = 0x0A;
    out[pos++] = 0x00; out[pos++] = 0x06; /* ext len = 6 */
    out[pos++] = 0x00; out[pos++] = 0x04; /* list len = 4 */
    out[pos++] = 0x11; out[pos++] = 0xEC; /* X25519MLKEM768 */
    out[pos++] = 0x00; out[pos++] = 0x1D; /* x25519 */

    /* 4. signature_algorithms (0x000D) */
    out[pos++] = 0x00; out[pos++] = 0x0D;
    out[pos++] = 0x00; out[pos++] = 0x12; /* ext len = 18 */
    out[pos++] = 0x00; out[pos++] = 0x10; /* list len = 16 */
    out[pos++] = 0x04; out[pos++] = 0x03; /* ecdsa_secp256r1_sha256 */
    out[pos++] = 0x05; out[pos++] = 0x03; /* ecdsa_secp384r1_sha384 */
    out[pos++] = 0x06; out[pos++] = 0x03; /* ecdsa_secp521r1_sha512 */
    out[pos++] = 0x08; out[pos++] = 0x04; /* rsa_pss_rsae_sha256 */
    out[pos++] = 0x08; out[pos++] = 0x05; /* rsa_pss_rsae_sha384 */
    out[pos++] = 0x08; out[pos++] = 0x06; /* rsa_pss_rsae_sha512 */
    out[pos++] = 0x04; out[pos++] = 0x01; /* rsa_pkcs1_sha256 */
    out[pos++] = 0x05; out[pos++] = 0x01; /* rsa_pkcs1_sha384 */

    /* 5. key_share (0x0033): RFC 10024 ML-KEM-768 ek (1184) || x25519_pub (32) + fallback 0x001D */
    {
        size_t ks_ext_len = shares_len + 2U;
        out[pos++] = 0x00; out[pos++] = 0x33;
        out[pos++] = (unsigned char)((ks_ext_len >> 8) & 0xFFU);
        out[pos++] = (unsigned char)(ks_ext_len & 0xFFU);
        out[pos++] = (unsigned char)((shares_len >> 8) & 0xFFU);
        out[pos++] = (unsigned char)(shares_len & 0xFFU);

        if (include_hybrid) {
            out[pos++] = 0x11; out[pos++] = 0xEC; /* group 0x11EC */
            out[pos++] = 0x04; out[pos++] = 0xC0; /* length 1216 = 1184 + 32 */
            memcpy(out + pos, mlkem_ek, UTILITY_MLKEM768_EK_BYTES);
            pos += UTILITY_MLKEM768_EK_BYTES;
            memcpy(out + pos, x25519_pub, 32);
            pos += 32;
        }
        if (include_x25519) {
            out[pos++] = 0x00; out[pos++] = 0x1D; /* group 0x001D */
            out[pos++] = 0x00; out[pos++] = 0x20; /* length 32 */
            memcpy(out + pos, x25519_pub, 32);
            pos += 32;
        }
    }

    /* 6. Optional cookie (0x002C) echoed from HelloRetryRequest */
    if (cookie && cookie_len > 0U) {
        size_t c_ext_len = cookie_len + 2U;
        out[pos++] = 0x00; out[pos++] = 0x2C;
        out[pos++] = (unsigned char)((c_ext_len >> 8) & 0xFFU);
        out[pos++] = (unsigned char)(c_ext_len & 0xFFU);
        out[pos++] = (unsigned char)((cookie_len >> 8) & 0xFFU);
        out[pos++] = (unsigned char)(cookie_len & 0xFFU);
        memcpy(out + pos, cookie, cookie_len);
        pos += cookie_len;
    }

    /* 7. ALPN (0x0010): "http/1.1" */
    out[pos++] = 0x00; out[pos++] = 0x10;
    out[pos++] = 0x00; out[pos++] = 0x0B;
    out[pos++] = 0x00; out[pos++] = 0x09;
    out[pos++] = 0x08;
    memcpy(out + pos, "http/1.1", 8);
    pos += 8;

    /* Patch extensions length and 24-bit handshake length */
    {
        size_t ext_total = pos - ext_start;
        size_t hs_len = pos - 4U;
        out[ext_len_pos]     = (unsigned char)(ext_total >> 8);
        out[ext_len_pos + 1] = (unsigned char)(ext_total & 0xFFU);
        out[1] = (unsigned char)((hs_len >> 16) & 0xFFU);
        out[2] = (unsigned char)((hs_len >> 8) & 0xFFU);
        out[3] = (unsigned char)(hs_len & 0xFFU);
    }
    return pos;
}

static int tls_parse_server_hello(
    const unsigned char *msg,
    size_t len,
    tls_sh_parsed_t *out
) {
    size_t pos;
    size_t sid_len;
    size_t ext_end;
    size_t hs_len;
    int got_tls13 = 0;
    int got_key = 0;

    if (!msg || !out || len < 42U || msg[0] != TLS_HS_SERVER_HELLO) {
        return -1;
    }
    memset(out, 0, sizeof(*out));

    hs_len = ((size_t)msg[1] << 16) | ((size_t)msg[2] << 8) | (size_t)msg[3];
    if (4U + hs_len > len || hs_len < 38U) {
        return -1;
    }
    out->hs_total_len = 4U + hs_len;
    len = out->hs_total_len;

    /* Check RFC 8446 §4.1.3 HelloRetryRequest magic random */
    if (tls_ct_memeq(msg + 6, g_tls_hrr_magic, 32U)) {
        out->is_hrr = 1;
    }

    pos = 4U + 2U + 32U; /* header + legacy_version + random */
    sid_len = msg[pos++];
    if (pos + sid_len + 5U > len) {
        return -1;
    }
    pos += sid_len;

    out->cipher_suite = (uint16_t)(((uint16_t)msg[pos] << 8) | (uint16_t)msg[pos + 1]);
    pos += 2U;
    pos += 1U; /* legacy compression method */

    if (out->cipher_suite != TLS_CS_AES_128_GCM_SHA256 &&
        out->cipher_suite != TLS_CS_CHACHA20_POLY1305_SHA256) {
        return -1;
    }

    ext_end = pos + 2U + (((size_t)msg[pos] << 8) | (size_t)msg[pos + 1]);
    pos += 2U;
    if (ext_end > len) {
        return -1;
    }

    while (pos + 4U <= ext_end) {
        uint16_t etype = (uint16_t)(((uint16_t)msg[pos] << 8) | (uint16_t)msg[pos + 1]);
        size_t elen = ((size_t)msg[pos + 2] << 8) | (size_t)msg[pos + 3];
        pos += 4U;
        if (pos + elen > ext_end) {
            return -1;
        }

        if (etype == TLS_EXT_SUPPORTED_VERSIONS && elen == 2U) {
            if (msg[pos] == 0x03 && msg[pos + 1] == 0x04) {
                got_tls13 = 1;
            }
        } else if (etype == TLS_EXT_COOKIE && elen >= 2U) {
            size_t clen = ((size_t)msg[pos] << 8) | (size_t)msg[pos + 1];
            if (clen + 2U == elen && clen <= TLS_MAX_COOKIE_LEN) {
                memcpy(out->cookie, msg + pos + 2, clen);
                out->cookie_len = clen;
            } else {
                return -1;
            }
        } else if (etype == TLS_EXT_KEY_SHARE) {
            if (out->is_hrr) {
                /* HRR key_share contains only 2-byte selected_group */
                if (elen == 2U) {
                    uint16_t grp = (uint16_t)(((uint16_t)msg[pos] << 8) | (uint16_t)msg[pos + 1]);
                    if (grp == UTILITY_TLS_GROUP_X25519MLKEM768 ||
                        grp == UTILITY_TLS_GROUP_X25519) {
                        out->group = grp;
                        got_key = 1;
                    }
                }
            } else if (elen >= 4U) {
                uint16_t grp  = (uint16_t)(((uint16_t)msg[pos] << 8) | (uint16_t)msg[pos + 1]);
                uint16_t klen = (uint16_t)(((uint16_t)msg[pos + 2] << 8) | (uint16_t)msg[pos + 3]);
                if (grp == UTILITY_TLS_GROUP_X25519MLKEM768 &&
                    klen == TLS_HYBRID_SERVER_KEX_LEN &&
                    elen == 4U + TLS_HYBRID_SERVER_KEX_LEN) {
                    /* RFC 10024 wire order: ML-KEM-768 ct (1088) FIRST, X25519 pub (32) SECOND */
                    memcpy(out->mlkem_ct, msg + pos + 4, UTILITY_MLKEM768_CT_BYTES);
                    memcpy(out->srv_x25519_pub, msg + pos + 4 + UTILITY_MLKEM768_CT_BYTES, 32U);
                    out->group = grp;
                    got_key = 1;
                } else if (grp == UTILITY_TLS_GROUP_X25519 &&
                           klen == 32U &&
                           elen == 36U) {
                    memcpy(out->srv_x25519_pub, msg + pos + 4, 32U);
                    out->group = grp;
                    got_key = 1;
                }
            }
        }
        pos += elen;
    }

    if (out->is_hrr) {
        /* HRR must select TLS 1.3 and either a supported key_share group or a cookie */
        if (!got_tls13) {
            return -1;
        }
        if (!got_key && out->cookie_len == 0U) {
            return -1;
        }
        return 0;
    }
    return (got_tls13 && got_key) ? 0 : -1;
}

static void tls_sha256_empty(unsigned char out[32]) {
    utility_sha256_ctx_t c;
    utility_sha256_init(&c);
    utility_sha256_final(&c, out);
}

static utility_error_t tls13_connect(
    int sock_fd,
    const char *sni_host,
    utility_proto_t desired_proto,
    int timeout_ms,
    void **out_tls_ctx,
    utility_proto_t *out_alpn_proto
) {
    tls13_ctx_t *ctx = NULL;
    utility_sha256_ctx_t transcript;
    unsigned char client_random[32];
    unsigned char session_id[32];
    unsigned char x25519_priv[32];
    unsigned char x25519_pub[32];
    unsigned char mlkem_rand[64];
    unsigned char mlkem_ek[UTILITY_MLKEM768_EK_BYTES];
    unsigned char mlkem_dk[UTILITY_MLKEM768_DK_BYTES];
    unsigned char shared_secret[64];
    size_t        shared_secret_len = 0;
    unsigned char ch_buf[4096];
    size_t        ch_len;
    unsigned char rec_buf[TLS_MAX_PLAINTEXT + 256U];
    unsigned char rec_type = 0;
    size_t        rec_len = 0;
    tls_sh_parsed_t sh;
    unsigned char empty_hash[32];
    unsigned char zeros[32];
    unsigned char early_secret[32];
    unsigned char derived1[32];
    unsigned char hs_secret[32];
    unsigned char c_hs_secret[32];
    unsigned char s_hs_secret[32];
    unsigned char derived2[32];
    unsigned char master_secret[32];
    unsigned char c_app_secret[32];
    unsigned char s_app_secret[32];
    unsigned char hs_hash[32];
    unsigned char *hs_accum = NULL;
    size_t        hs_accum_len = 0;
    size_t        hs_accum_cap = 0;
    int           got_server_finished = 0;
    int           did_hrr = 0;
    utility_error_t rc = UTILITY_ERROR;

    (void)desired_proto;
    g_tls_last_group = 0U;
    g_tls_last_cipher = 0U;
    g_tls_last_hrr = 0;

    if (!out_tls_ctx || sock_fd < 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    *out_tls_ctx = NULL;
    if (out_alpn_proto) {
        *out_alpn_proto = UTILITY_PROTO_HTTP1_1;
    }

    ctx = (tls13_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    ctx->fd = sock_fd;

    /* 1. Generate ephemeral CSPRNG material for ClientHello, X25519, and ML-KEM-768 */
    if (tls_urandom(client_random, 32) != 0 ||
        tls_urandom(session_id, 32) != 0 ||
        tls_urandom(x25519_priv, 32) != 0 ||
        tls_urandom(mlkem_rand, 64) != 0) {
        rc = UTILITY_ERROR;
        goto cleanup_fail;
    }

    utility_x25519_public_key(x25519_pub, x25519_priv);
    if (utility_mlkem768_keygen(mlkem_ek, mlkem_dk, mlkem_rand) != 0) {
        rc = UTILITY_ERROR;
        goto cleanup_fail;
    }
    tls_zeroize(mlkem_rand, sizeof(mlkem_rand));

    /* 2. Build & send dual-offer ClientHello (0x11EC + 0x001D) */
    ch_len = utility_tls13_hybrid_format_client_hello(
        ch_buf, sizeof(ch_buf), sni_host,
        client_random, session_id, mlkem_ek, x25519_pub,
        0U, NULL, 0U
    );
    if (ch_len == 0) {
        rc = UTILITY_ERROR_BUFFER_OVERFLOW;
        goto cleanup_fail;
    }

    utility_sha256_init(&transcript);
    utility_sha256_update(&transcript, ch_buf, ch_len);

    rc = tls_send_record(ctx, TLS_REC_HANDSHAKE, ch_buf, ch_len, timeout_ms);
    if (rc != UTILITY_SUCCESS) {
        goto cleanup_fail;
    }

    /* 3. Receive ServerHello (or HelloRetryRequest) */
    rc = tls_recv_record_blocking(ctx, &rec_type, rec_buf, &rec_len, timeout_ms);
    if (rc != UTILITY_SUCCESS || rec_type != TLS_REC_HANDSHAKE) {
        rc = (rc != UTILITY_SUCCESS) ? rc : UTILITY_ERR_PROTOCOL;
        goto cleanup_fail;
    }
    if (tls_parse_server_hello(rec_buf, rec_len, &sh) != 0) {
        rc = UTILITY_ERR_PROTOCOL;
        goto cleanup_fail;
    }

    /* 3B. Handle RFC 8446 §4.4.1 HelloRetryRequest (at most once) */
    if (sh.is_hrr) {
        unsigned char ch1_hash[32];
        unsigned char msg_hash[36];
        uint16_t retry_group = sh.group;

        did_hrr = 1;
        g_tls_last_hrr = 1;

        /* Replace transcript(CH1) with synthetic message_hash(0xFE, 0, 0, 32, Hash(CH1)) */
        utility_sha256_final(&transcript, ch1_hash);
        msg_hash[0] = TLS_HS_MESSAGE_HASH;
        msg_hash[1] = 0;
        msg_hash[2] = 0;
        msg_hash[3] = 32;
        memcpy(msg_hash + 4, ch1_hash, 32);

        utility_sha256_init(&transcript);
        utility_sha256_update(&transcript, msg_hash, sizeof(msg_hash));
        utility_sha256_update(&transcript, rec_buf, sh.hs_total_len);

        /* Rebuild ClientHello2 with requested group (or dual if cookie-only HRR) + cookie */
        ch_len = utility_tls13_hybrid_format_client_hello(
            ch_buf, sizeof(ch_buf), sni_host,
            client_random, session_id, mlkem_ek, x25519_pub,
            retry_group, sh.cookie, sh.cookie_len
        );
        if (ch_len == 0) {
            rc = UTILITY_ERROR_BUFFER_OVERFLOW;
            goto cleanup_fail;
        }
        utility_sha256_update(&transcript, ch_buf, ch_len);

        /* Send ChangeCipherSpec middlebox compat record before CH2 if needed? Optional; send CH2 */
        rc = tls_send_record(ctx, TLS_REC_HANDSHAKE, ch_buf, ch_len, timeout_ms);
        if (rc != UTILITY_SUCCESS) {
            goto cleanup_fail;
        }

        /* Receive real ServerHello */
        rc = tls_recv_record_blocking(ctx, &rec_type, rec_buf, &rec_len, timeout_ms);
        if (rc != UTILITY_SUCCESS || rec_type != TLS_REC_HANDSHAKE) {
            rc = (rc != UTILITY_SUCCESS) ? rc : UTILITY_ERR_PROTOCOL;
            goto cleanup_fail;
        }
        if (tls_parse_server_hello(rec_buf, rec_len, &sh) != 0 || sh.is_hrr) {
            rc = UTILITY_ERR_PROTOCOL;
            goto cleanup_fail;
        }
    }

    (void)did_hrr;
    ctx->cipher_suite = sh.cipher_suite;
    ctx->negotiated_group = sh.group;
    utility_sha256_update(&transcript, rec_buf, sh.hs_total_len);

    /* 4. Derive Shared Secret Z (RFC 10024: ML-KEM-768 ss FIRST || X25519 ss SECOND) */
    if (sh.group == UTILITY_TLS_GROUP_X25519MLKEM768) {
        if (utility_mlkem768_decaps(shared_secret, sh.mlkem_ct, mlkem_dk) != 0) {
            rc = UTILITY_ERR_PROTOCOL;
            goto cleanup_fail;
        }
        utility_x25519(shared_secret + UTILITY_MLKEM768_SS_BYTES, x25519_priv, sh.srv_x25519_pub);
        shared_secret_len = UTILITY_MLKEM768_SS_BYTES + 32U; /* 64 bytes */
    } else if (sh.group == UTILITY_TLS_GROUP_X25519) {
        utility_x25519(shared_secret, x25519_priv, sh.srv_x25519_pub);
        shared_secret_len = 32U;
    } else {
        rc = UTILITY_ERR_PROTOCOL;
        goto cleanup_fail;
    }

    /* Immediately scrub ephemeral private keys */
    tls_zeroize(mlkem_dk, sizeof(mlkem_dk));
    tls_zeroize(x25519_priv, sizeof(x25519_priv));

    /* 5. RFC 8446 Section 7.1 Handshake Key Schedule */
    memset(zeros, 0, sizeof(zeros));
    tls_sha256_empty(empty_hash);
    utility_hkdf_extract(zeros, 32, zeros, 32, early_secret);
    utility_hkdf_expand_label(early_secret, "derived", empty_hash, 32, derived1, 32);
    utility_hkdf_extract(derived1, 32, shared_secret, shared_secret_len, hs_secret);
    tls_zeroize(shared_secret, sizeof(shared_secret));

    {
        utility_sha256_ctx_t snap = transcript;
        utility_sha256_final(&snap, hs_hash);
    }
    utility_hkdf_expand_label(hs_secret, "c hs traffic", hs_hash, 32, c_hs_secret, 32);
    utility_hkdf_expand_label(hs_secret, "s hs traffic", hs_hash, 32, s_hs_secret, 32);

    tls_derive_traffic_keys(ctx->cipher_suite, c_hs_secret, ctx->c_key, ctx->c_iv);
    tls_derive_traffic_keys(ctx->cipher_suite, s_hs_secret, ctx->s_key, ctx->s_iv);
    ctx->c_seq = 0;
    ctx->s_seq = 0;
    ctx->tx_encrypted = 1;
    ctx->rx_encrypted = 1;

    /* 6. Read encrypted server handshake flight until Server Finished */
    while (!got_server_finished) {
        size_t pos = 0;

        rc = tls_recv_record_blocking(ctx, &rec_type, rec_buf, &rec_len, timeout_ms);
        if (rc != UTILITY_SUCCESS || rec_type != TLS_REC_HANDSHAKE) {
            rc = (rc != UTILITY_SUCCESS) ? rc : UTILITY_ERR_PROTOCOL;
            goto cleanup_fail;
        }

        if (hs_accum_len + rec_len > hs_accum_cap) {
            size_t ncap = (hs_accum_cap == 0) ? 16384U : (hs_accum_cap * 2U);
            unsigned char *nbuf;
            while (ncap < hs_accum_len + rec_len) {
                ncap *= 2U;
            }
            if (ncap > 262144U) {
                rc = UTILITY_ERROR_BUFFER_OVERFLOW;
                goto cleanup_fail;
            }
            nbuf = (unsigned char *)realloc(hs_accum, ncap);
            if (!nbuf) {
                rc = UTILITY_ERROR_MEMORY_ALLOCATION;
                goto cleanup_fail;
            }
            hs_accum = nbuf;
            hs_accum_cap = ncap;
        }
        memcpy(hs_accum + hs_accum_len, rec_buf, rec_len);
        hs_accum_len += rec_len;

        while (pos + 4U <= hs_accum_len) {
            unsigned char mtype = hs_accum[pos];
            size_t mlen = ((size_t)hs_accum[pos + 1] << 16) |
                          ((size_t)hs_accum[pos + 2] << 8) |
                          (size_t)hs_accum[pos + 3];
            if (pos + 4U + mlen > hs_accum_len) {
                break; /* wait for next record */
            }
            if (mtype == TLS_HS_FINISHED) {
                unsigned char fin_key[32];
                unsigned char expected_mac[32];
                utility_sha256_ctx_t snap = transcript;

                if (mlen != 32U) {
                    rc = UTILITY_ERR_PROTOCOL;
                    goto cleanup_fail;
                }
                utility_sha256_final(&snap, hs_hash);
                utility_hkdf_expand_label(s_hs_secret, "finished", NULL, 0, fin_key, 32);
                utility_hmac_sha256(fin_key, 32, hs_hash, 32, expected_mac);
                tls_zeroize(fin_key, sizeof(fin_key));

                if (!tls_ct_memeq(expected_mac, hs_accum + pos + 4U, 32)) {
                    tls_zeroize(expected_mac, sizeof(expected_mac));
                    rc = UTILITY_ERR_CHECKSUM;
                    goto cleanup_fail;
                }
                tls_zeroize(expected_mac, sizeof(expected_mac));
                utility_sha256_update(&transcript, hs_accum + pos, 4U + mlen);
                got_server_finished = 1;
                pos += 4U + mlen;
                break;
            }
            /* EncryptedExtensions / Certificate / CertificateVerify */
            utility_sha256_update(&transcript, hs_accum + pos, 4U + mlen);
            pos += 4U + mlen;
        }
        if (pos > 0) {
            size_t rem = hs_accum_len - pos;
            if (rem > 0) {
                memmove(hs_accum, hs_accum + pos, rem);
            }
            hs_accum_len = rem;
        }
    }
    free(hs_accum);
    hs_accum = NULL;

    /* 7. Derive Application Traffic Keys (before Client Finished per RFC 8446) */
    {
        utility_sha256_ctx_t snap = transcript;
        utility_sha256_final(&snap, hs_hash);
    }
    utility_hkdf_expand_label(hs_secret, "derived", empty_hash, 32, derived2, 32);
    utility_hkdf_extract(derived2, 32, zeros, 32, master_secret);
    utility_hkdf_expand_label(master_secret, "c ap traffic", hs_hash, 32, c_app_secret, 32);
    utility_hkdf_expand_label(master_secret, "s ap traffic", hs_hash, 32, s_app_secret, 32);

    /* 8. Send Client Finished encrypted with client handshake keys */
    {
        unsigned char fin_key[32];
        unsigned char fin_msg[36];
        fin_msg[0] = TLS_HS_FINISHED;
        fin_msg[1] = 0;
        fin_msg[2] = 0;
        fin_msg[3] = 32;
        utility_hkdf_expand_label(c_hs_secret, "finished", NULL, 0, fin_key, 32);
        utility_hmac_sha256(fin_key, 32, hs_hash, 32, fin_msg + 4);
        tls_zeroize(fin_key, sizeof(fin_key));

        rc = tls_send_record(ctx, TLS_REC_HANDSHAKE, fin_msg, sizeof(fin_msg), timeout_ms);
        tls_zeroize(fin_msg, sizeof(fin_msg));
        if (rc != UTILITY_SUCCESS) {
            goto cleanup_fail;
        }
    }

    /* 9. Switch both directions to Application Traffic Keys */
    tls_derive_traffic_keys(ctx->cipher_suite, c_app_secret, ctx->c_key, ctx->c_iv);
    tls_derive_traffic_keys(ctx->cipher_suite, s_app_secret, ctx->s_key, ctx->s_iv);
    ctx->c_seq = 0;
    ctx->s_seq = 0;

    g_tls_last_group = ctx->negotiated_group;
    g_tls_last_cipher = ctx->cipher_suite;

    {
        const char *trace_env = getenv("ARCH_UTILS_TLS_TRACE");
        if (trace_env && trace_env[0] == '1') {
            const char *gname = (ctx->negotiated_group == UTILITY_TLS_GROUP_X25519MLKEM768)
                ? "X25519MLKEM768"
                : (ctx->negotiated_group == UTILITY_TLS_GROUP_X25519 ? "X25519" : "unknown");
            fprintf(stderr, "[TLS-TRACE] host=%s group=0x%04X (%s) hrr=%d\n",
                    (sni_host && sni_host[0]) ? sni_host : "-",
                    (unsigned int)ctx->negotiated_group, gname, did_hrr);
        }
    }

    tls_zeroize(mlkem_ek, sizeof(mlkem_ek));
    tls_zeroize(early_secret, sizeof(early_secret));
    tls_zeroize(derived1, sizeof(derived1));
    tls_zeroize(hs_secret, sizeof(hs_secret));
    tls_zeroize(c_hs_secret, sizeof(c_hs_secret));
    tls_zeroize(s_hs_secret, sizeof(s_hs_secret));
    tls_zeroize(derived2, sizeof(derived2));
    tls_zeroize(master_secret, sizeof(master_secret));
    tls_zeroize(c_app_secret, sizeof(c_app_secret));
    tls_zeroize(s_app_secret, sizeof(s_app_secret));

    *out_tls_ctx = ctx;
    return UTILITY_SUCCESS;

cleanup_fail:
    tls_zeroize(mlkem_rand, sizeof(mlkem_rand));
    tls_zeroize(mlkem_dk, sizeof(mlkem_dk));
    tls_zeroize(mlkem_ek, sizeof(mlkem_ek));
    tls_zeroize(x25519_priv, sizeof(x25519_priv));
    tls_zeroize(shared_secret, sizeof(shared_secret));
    tls_zeroize(early_secret, sizeof(early_secret));
    tls_zeroize(derived1, sizeof(derived1));
    tls_zeroize(hs_secret, sizeof(hs_secret));
    tls_zeroize(c_hs_secret, sizeof(c_hs_secret));
    tls_zeroize(s_hs_secret, sizeof(s_hs_secret));
    tls_zeroize(derived2, sizeof(derived2));
    tls_zeroize(master_secret, sizeof(master_secret));
    tls_zeroize(c_app_secret, sizeof(c_app_secret));
    tls_zeroize(s_app_secret, sizeof(s_app_secret));
    if (hs_accum) {
        free(hs_accum);
    }
    if (ctx) {
        tls_zeroize(ctx, sizeof(*ctx));
        free(ctx);
    }
    return rc;
}

static long tls13_read(void *tls_ctx, void *buf, size_t len, int *out_would_block) {
    tls13_ctx_t *ctx = (tls13_ctx_t *)tls_ctx;

    if (out_would_block) {
        *out_would_block = 0;
    }
    if (!ctx || !buf) {
        return -1;
    }

    for (;;) {
        size_t need;

        if (ctx->app_pos < ctx->app_len) {
            size_t avail = ctx->app_len - ctx->app_pos;
            size_t take = (len < avail) ? len : avail;
            memcpy(buf, ctx->app_buf + ctx->app_pos, take);
            ctx->app_pos += take;
            if (ctx->app_pos == ctx->app_len) {
                ctx->app_pos = 0;
                ctx->app_len = 0;
            }
            return (long)take;
        }
        if (ctx->eof) {
            return 0;
        }

        /* Assemble 5-byte record header + full payload non-blockingly */
        if (ctx->rx_raw_len < 5U) {
            need = 5U - ctx->rx_raw_len;
        } else {
            size_t rlen = ((size_t)ctx->rx_raw[3] << 8) | (size_t)ctx->rx_raw[4];
            if (rlen > TLS_MAX_PLAINTEXT + 256U) {
                return -1;
            }
            need = (5U + rlen) - ctx->rx_raw_len;
        }

        if (need > 0) {
            ssize_t n = recv(ctx->fd, ctx->rx_raw + ctx->rx_raw_len, need, 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    if (out_would_block) {
                        *out_would_block = 1;
                    }
                    return -1;
                }
                return -1;
            }
            if (n == 0) {
                ctx->eof = 1;
                return 0;
            }
            ctx->rx_raw_len += (size_t)n;
            if (ctx->rx_raw_len < 5U) {
                continue;
            }
            {
                size_t rlen = ((size_t)ctx->rx_raw[3] << 8) | (size_t)ctx->rx_raw[4];
                if (ctx->rx_raw_len < 5U + rlen) {
                    continue;
                }
            }
        }

        /* Full wire record assembled */
        {
            unsigned char rtype = ctx->rx_raw[0];
            size_t rlen = ((size_t)ctx->rx_raw[3] << 8) | (size_t)ctx->rx_raw[4];
            unsigned char inner_type = 0;
            size_t pt_len = 0;
            utility_error_t rc;

            ctx->rx_raw_len = 0;

            if (rtype == TLS_REC_CHANGE_CIPHER_SPEC) {
                continue;
            }
            if (rtype != TLS_REC_APPLICATION_DATA) {
                ctx->eof = 1;
                return 0;
            }
            rc = tls_decrypt_record(
                ctx, ctx->rx_raw, ctx->rx_raw + 5, rlen,
                &inner_type, ctx->app_buf, &pt_len
            );
            if (rc != UTILITY_SUCCESS) {
                return -1;
            }
            if (inner_type == TLS_REC_APPLICATION_DATA) {
                ctx->app_pos = 0;
                ctx->app_len = pt_len;
                continue;
            }
            if (inner_type == TLS_REC_HANDSHAKE) {
                /* Post-handshake NewSessionTicket / KeyUpdate: skip cleanly */
                continue;
            }
            if (inner_type == TLS_REC_ALERT) {
                if (pt_len >= 2U && ctx->app_buf[1] == 0) {
                    /* close_notify */
                    ctx->eof = 1;
                    return 0;
                }
                return -1;
            }
            return -1;
        }
    }
}

static long tls13_write(void *tls_ctx, const void *buf, size_t len, int *out_would_block) {
    tls13_ctx_t *ctx = (tls13_ctx_t *)tls_ctx;
    size_t chunk;
    utility_error_t rc;

    if (out_would_block) {
        *out_would_block = 0;
    }
    if (!ctx || !buf) {
        return -1;
    }
    if (len == 0) {
        return 0;
    }
    chunk = (len > TLS_MAX_PLAINTEXT) ? TLS_MAX_PLAINTEXT : len;
    rc = tls_send_record(ctx, TLS_REC_APPLICATION_DATA, (const unsigned char *)buf, chunk, 30000);
    if (rc != UTILITY_SUCCESS) {
        return -1;
    }
    return (long)chunk;
}

static void tls13_close(void *tls_ctx) {
    tls13_ctx_t *ctx = (tls13_ctx_t *)tls_ctx;
    if (!ctx) {
        return;
    }
    tls_zeroize(ctx, sizeof(*ctx));
    free(ctx);
}

const utility_tls_driver_t g_utility_tls13_driver = {
    "arch-utils-tls13-hybrid-c89",
    0, /* supports_http2 (ALPN http/1.1) */
    0, /* supports_http3 */
    tls13_connect,
    tls13_read,
    tls13_write,
    tls13_close
};

void utility_tls13_register_default(void) {
    utility_net_register_tls_driver(&g_utility_tls13_driver);
}
