/******************************************************************************
- Filename:    utility_zstd.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming ZSTD (RFC 8878) engine:
               pure C89 xxHash64, skippable & multi-frame support, Raw/RLE/
               Compressed blocks, 1-stream & 4-stream Huffman + FSE weights,
               Predefined/RLE/FSE/Repeat sequence decoders, repeat-offset
               state machine, 64 MB OOM window cap, and spec-valid ZSTD packer.
               Zero libzstd external dependency; zero ULL literals.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_zstd.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

/* --- 1. Little-Endian & Bit Helpers --- */

static uint16_t z_le16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t z_le32(const unsigned char *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t z_le64(const unsigned char *p) {
    uint32_t lo = z_le32(p);
    uint32_t hi = z_le32(p + 4);
    return (((uint64_t)hi) << 32) | (uint64_t)lo;
}

static void z_put_le32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8) & 0xFFU);
    p[2] = (unsigned char)((v >> 16) & 0xFFU);
    p[3] = (unsigned char)((v >> 24) & 0xFFU);
}

static unsigned int z_highbit32(uint32_t v) {
    unsigned int b = 0U;
    while (v > 1UL) {
        v >>= 1;
        b++;
    }
    return b;
}

/* --- 2. Pure C89 Streaming xxHash64 (Zero ULL Suffixes) --- */

static uint64_t xxh_rotl64(uint64_t x, unsigned int r) {
    return (x << r) | (x >> (64U - r));
}

static uint64_t xxh_p1(void) { return UTILITY_U64_C(0x9E3779B1UL, 0x85EBCA87UL); }
static uint64_t xxh_p2(void) { return UTILITY_U64_C(0xC2B2AE3DUL, 0x27D4EB4FUL); }
static uint64_t xxh_p3(void) { return UTILITY_U64_C(0x165667B1UL, 0x9E3779F9UL); }
static uint64_t xxh_p4(void) { return UTILITY_U64_C(0x85EBCA77UL, 0xC2B2AE63UL); }
static uint64_t xxh_p5(void) { return UTILITY_U64_C(0x27D4EB2FUL, 0x165667C5UL); }

static uint64_t xxh_round(uint64_t acc, uint64_t input) {
    acc += input * xxh_p2();
    acc = xxh_rotl64(acc, 31U);
    acc *= xxh_p1();
    return acc;
}

static uint64_t xxh_merge_round(uint64_t acc, uint64_t val) {
    val = xxh_round(0, val);
    acc ^= val;
    acc = acc * xxh_p1() + xxh_p4();
    return acc;
}

void utility_xxh64_init(utility_xxh64_t *s, uint64_t seed) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->v1 = seed + xxh_p1() + xxh_p2();
    s->v2 = seed + xxh_p2();
    s->v3 = seed;
    s->v4 = seed - xxh_p1();
}

void utility_xxh64_update(utility_xxh64_t *s, const unsigned char *data, size_t len) {
    const unsigned char *p = data;
    const unsigned char *end;

    if (!s || !data || len == 0U) {
        return;
    }
    s->total_len += (uint64_t)len;
    end = p + len;

    if (s->memsize + len < 32U) {
        memcpy(s->mem + s->memsize, p, len);
        s->memsize += len;
        return;
    }

    if (s->memsize > 0U) {
        size_t fill = 32U - s->memsize;
        memcpy(s->mem + s->memsize, p, fill);
        s->v1 = xxh_round(s->v1, z_le64(s->mem));
        s->v2 = xxh_round(s->v2, z_le64(s->mem + 8));
        s->v3 = xxh_round(s->v3, z_le64(s->mem + 16));
        s->v4 = xxh_round(s->v4, z_le64(s->mem + 24));
        p += fill;
        s->memsize = 0U;
    }

    while ((size_t)(end - p) >= 32U) {
        s->v1 = xxh_round(s->v1, z_le64(p));
        s->v2 = xxh_round(s->v2, z_le64(p + 8));
        s->v3 = xxh_round(s->v3, z_le64(p + 16));
        s->v4 = xxh_round(s->v4, z_le64(p + 24));
        p += 32;
    }

    if (p < end) {
        s->memsize = (size_t)(end - p);
        memcpy(s->mem, p, s->memsize);
    }
}

uint64_t utility_xxh64_final(const utility_xxh64_t *s) {
    uint64_t h64;
    const unsigned char *p;
    const unsigned char *end;

    if (!s) {
        return 0;
    }
    if (s->total_len >= (uint64_t)32U) {
        h64 = xxh_rotl64(s->v1, 1U) +
              xxh_rotl64(s->v2, 7U) +
              xxh_rotl64(s->v3, 12U) +
              xxh_rotl64(s->v4, 18U);
        h64 = xxh_merge_round(h64, s->v1);
        h64 = xxh_merge_round(h64, s->v2);
        h64 = xxh_merge_round(h64, s->v3);
        h64 = xxh_merge_round(h64, s->v4);
    } else {
        h64 = s->v3 + xxh_p5();
    }

    h64 += s->total_len;

    p = s->mem;
    end = s->mem + s->memsize;
    while ((size_t)(end - p) >= 8U) {
        uint64_t k1 = xxh_round(0, z_le64(p));
        h64 ^= k1;
        h64 = xxh_rotl64(h64, 27U) * xxh_p1() + xxh_p4();
        p += 8;
    }
    if ((size_t)(end - p) >= 4U) {
        h64 ^= ((uint64_t)z_le32(p)) * xxh_p1();
        h64 = xxh_rotl64(h64, 23U) * xxh_p2() + xxh_p3();
        p += 4;
    }
    while (p < end) {
        h64 ^= ((uint64_t)(*p)) * xxh_p5();
        h64 = xxh_rotl64(h64, 11U) * xxh_p1();
        p++;
    }

    h64 ^= h64 >> 33;
    h64 *= xxh_p2();
    h64 ^= h64 >> 29;
    h64 *= xxh_p3();
    h64 ^= h64 >> 32;
    return h64;
}

/* --- 3. Reverse Bitstream Reader (RFC 8878 FSE / Huffman / Sequences) --- */

typedef struct {
    const unsigned char *buf;
    size_t               bits_left; /* Total readable bits below sentinel 1-bit */
} zstd_rev_br_t;

static int z_rev_br_init(zstd_rev_br_t *br, const unsigned char *buf, size_t len) {
    unsigned char last;
    unsigned int top;
    if (!buf || len == 0U) {
        return -1;
    }
    last = buf[len - 1U];
    if (last == 0U) {
        return -1; /* Missing sentinel 1-bit */
    }
    top = z_highbit32((uint32_t)last);
    br->buf = buf;
    br->bits_left = (len - 1U) * 8U + (size_t)top;
    return 0;
}

/* Read nbits (0..31) from MSB-side of reverse bitstream; returns -1 on underflow */
static int z_rev_br_read(zstd_rev_br_t *br, unsigned int nbits, uint32_t *out) {
    uint32_t val = 0UL;
    unsigned int i;
    if (nbits == 0U) {
        *out = 0UL;
        return 0;
    }
    if (nbits > br->bits_left) {
        return -1;
    }
    for (i = 0U; i < nbits; i++) {
        size_t bit_idx = br->bits_left - 1U;
        unsigned int bit = (unsigned int)((br->buf[bit_idx >> 3] >> (bit_idx & 7U)) & 1U);
        val = (val << 1) | (uint32_t)bit;
        br->bits_left--;
    }
    *out = val;
    return 0;
}

/* Peek nbits (1..11) from MSB-side of reverse bitstream, zero-padding past bit 0 */
static uint32_t z_rev_br_peek_pad(const zstd_rev_br_t *br, unsigned int nbits) {
    uint32_t val = 0UL;
    unsigned int i;
    for (i = 0U; i < nbits; i++) {
        val <<= 1;
        if ((size_t)i < br->bits_left) {
            size_t bit_idx = br->bits_left - 1U - (size_t)i;
            val |= (uint32_t)((br->buf[bit_idx >> 3] >> (bit_idx & 7U)) & 1U);
        }
    }
    return val;
}

/* --- 4. Forward Bitstream Reader (FSE Distribution Table Header) --- */

typedef struct {
    const unsigned char *buf;
    size_t               len;
    size_t               bit_pos;
} zstd_fwd_br_t;

static uint32_t z_fwd_peek(const zstd_fwd_br_t *br, unsigned int nbits) {
    uint32_t val = 0UL;
    unsigned int i;
    for (i = 0U; i < nbits; i++) {
        size_t idx = br->bit_pos + (size_t)i;
        size_t byte_i = idx >> 3;
        if (byte_i < br->len) {
            uint32_t bit = (uint32_t)((br->buf[byte_i] >> (idx & 7U)) & 1U);
            val |= bit << i;
        }
    }
    return val;
}

static int z_fwd_read(zstd_fwd_br_t *br, unsigned int nbits, uint32_t *out) {
    if (br->bit_pos + (size_t)nbits > br->len * 8U) {
        return -1;
    }
    *out = z_fwd_peek(br, nbits);
    br->bit_pos += (size_t)nbits;
    return 0;
}

/* --- 5. FSE Table Reading & Construction (RFC 8878 Section 4.1.1) --- */

static int z_fse_build_table(
    utility_zstd_fse_table_t *tbl,
    const int16_t            *norm,
    unsigned int              max_sym,
    unsigned int              acc_log
) {
    unsigned int table_size;
    unsigned int mask;
    unsigned int step;
    unsigned int high_thresh;
    unsigned int s;
    unsigned int pos;
    unsigned int u;
    uint16_t sym_next[256];

    if (acc_log > UTILITY_ZSTD_FSE_MAX_LOG || max_sym > 255U) {
        return -1;
    }
    table_size = 1U << acc_log;
    mask = table_size - 1U;
    step = (table_size >> 1) + (table_size >> 3) + 3U;
    high_thresh = table_size - 1U;

    memset(tbl->entries, 0, sizeof(tbl->entries[0]) * table_size);
    memset(sym_next, 0, sizeof(sym_next));

    /* Step 1: Place probability -1 symbols at high end */
    for (s = 0U; s <= max_sym; s++) {
        if (norm[s] == -1) {
            tbl->entries[high_thresh].symbol = (unsigned char)s;
            if (high_thresh == 0U && s < max_sym) {
                /* Wait: check after loop if underflow occurred */
            }
            high_thresh--;
            sym_next[s] = 1U;
        }
    }

    /* Step 2: Spread positive-probability symbols */
    pos = 0U;
    for (s = 0U; s <= max_sym; s++) {
        int i;
        if (norm[s] <= 0) {
            continue;
        }
        sym_next[s] = (uint16_t)norm[s];
        for (i = 0; i < (int)norm[s]; i++) {
            tbl->entries[pos].symbol = (unsigned char)s;
            do {
                pos = (pos + step) & mask;
            } while (pos > high_thresh);
        }
    }
    if (pos != 0U) {
        return -1;
    }

    /* Step 3: Populate nb_bits and new_state base */
    for (u = 0U; u < table_size; u++) {
        unsigned int sym = (unsigned int)tbl->entries[u].symbol;
        uint32_t next_st = (uint32_t)sym_next[sym]++;
        unsigned int nb = acc_log - z_highbit32(next_st);
        tbl->entries[u].nb_bits = (unsigned char)nb;
        tbl->entries[u].base = (uint16_t)((next_st << nb) - (uint32_t)table_size);
    }

    tbl->log = acc_log;
    tbl->ready = 1;
    return 0;
}

static void z_fse_build_rle(utility_zstd_fse_table_t *tbl, unsigned char sym) {
    tbl->entries[0].symbol = sym;
    tbl->entries[0].nb_bits = 0U;
    tbl->entries[0].base = 0U;
    tbl->log = 0U;
    tbl->ready = 1;
}

static int z_fse_read_table(
    const unsigned char      *src,
    size_t                    src_len,
    size_t                   *consumed,
    unsigned int              max_sym_limit,
    unsigned int              max_acc_log,
    utility_zstd_fse_table_t *tbl
) {
    zstd_fwd_br_t br;
    uint32_t raw_log = 0UL;
    unsigned int acc_log;
    int32_t remaining;
    int32_t threshold;
    unsigned int nb_bits;
    unsigned int sym = 0U;
    int prev_zero = 0;
    int16_t norm[256];

    if (src_len == 0U || max_sym_limit > 255U) {
        return -1;
    }
    memset(norm, 0, sizeof(norm));
    br.buf = src;
    br.len = src_len;
    br.bit_pos = 0U;

    if (z_fwd_read(&br, 4U, &raw_log) != 0) {
        return -1;
    }
    acc_log = (unsigned int)raw_log + 5U;
    if (acc_log > max_acc_log || acc_log > UTILITY_ZSTD_FSE_MAX_LOG) {
        return -1;
    }

    remaining = (int32_t)(1U << acc_log) + 1;
    threshold = (int32_t)(1U << acc_log);
    nb_bits = acc_log + 1U;

    while (remaining > 1 && sym <= max_sym_limit) {
        if (prev_zero) {
            uint32_t rep = 0UL;
            for (;;) {
                if (z_fwd_read(&br, 2U, &rep) != 0) {
                    return -1;
                }
                sym += (unsigned int)rep;
                if (sym > max_sym_limit + 1U) {
                    return -1;
                }
                if (rep < 3UL) {
                    break;
                }
            }
            if (sym > max_sym_limit) {
                break;
            }
        }

        {
            int32_t max_small = (2 * threshold - 1) - remaining;
            uint32_t low = 0UL;
            int32_t count;

            if (br.bit_pos + (size_t)(nb_bits - 1U) > br.len * 8U) {
                return -1;
            }
            low = z_fwd_peek(&br, nb_bits - 1U);
            if ((int32_t)low < max_small) {
                count = (int32_t)low;
                br.bit_pos += (size_t)(nb_bits - 1U);
            } else {
                uint32_t full;
                if (br.bit_pos + (size_t)nb_bits > br.len * 8U) {
                    return -1;
                }
                full = z_fwd_peek(&br, nb_bits);
                br.bit_pos += (size_t)nb_bits;
                count = (int32_t)full;
                if (count >= threshold) {
                    count -= max_small;
                }
            }

            count--; /* -1 => less than 1, 0 => zero, >0 => exact prob */
            if (count == -1) {
                remaining -= 1;
            } else {
                remaining -= count;
            }
            if (remaining < 1) {
                return -1;
            }
            norm[sym++] = (int16_t)count;
            prev_zero = (count == 0) ? 1 : 0;

            while (remaining < threshold) {
                nb_bits--;
                threshold >>= 1;
            }
        }
    }

    if (remaining != 1 || sym == 0U) {
        return -1;
    }

    *consumed = (br.bit_pos + 7U) >> 3;
    if (*consumed > src_len) {
        return -1;
    }

    return z_fse_build_table(tbl, norm, sym - 1U, acc_log);
}

/* --- 6. Predefined Default Sequence FSE Tables (RFC 8878 3.1.1.3.2.2) --- */

static const int16_t k_ll_default_norm[36] = {
    4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1,
    -1, -1, -1, -1
};

static const int16_t k_of_default_norm[29] = {
    1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1
};

static const int16_t k_ml_default_norm[53] = {
    1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1,
    -1, -1, -1, -1, -1
};

static const uint32_t k_ll_base[36] = {
    0UL, 1UL, 2UL, 3UL, 4UL, 5UL, 6UL, 7UL,
    8UL, 9UL, 10UL, 11UL, 12UL, 13UL, 14UL, 15UL,
    16UL, 18UL, 20UL, 22UL, 24UL, 28UL, 32UL, 40UL,
    48UL, 64UL, 128UL, 256UL, 512UL, 1024UL, 2048UL, 4096UL,
    8192UL, 16384UL, 32768UL, 65536UL
};

static const unsigned char k_ll_bits[36] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12,
    13, 14, 15, 16
};

static const uint32_t k_ml_base[53] = {
    3UL, 4UL, 5UL, 6UL, 7UL, 8UL, 9UL, 10UL,
    11UL, 12UL, 13UL, 14UL, 15UL, 16UL, 17UL, 18UL,
    19UL, 20UL, 21UL, 22UL, 23UL, 24UL, 25UL, 26UL,
    27UL, 28UL, 29UL, 30UL, 31UL, 32UL, 33UL, 34UL,
    35UL, 37UL, 39UL, 41UL, 43UL, 47UL, 51UL, 59UL,
    67UL, 83UL, 99UL, 131UL, 259UL, 515UL, 1027UL, 2051UL,
    4099UL, 8195UL, 16387UL, 32771UL, 65539UL
};

static const unsigned char k_ml_bits[53] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11,
    12, 13, 14, 15, 16
};

/* --- 7. Huffman Table Reader & Stream Decoder (RFC 8878 Section 4.2) --- */

static int z_huf_read_table(
    const unsigned char      *src,
    size_t                    src_len,
    size_t                   *consumed,
    utility_zstd_huf_table_t *htbl
) {
    unsigned char hbyte;
    unsigned char weights[256];
    unsigned int num_weights = 0U;
    uint32_t weight_sum = 0UL;
    unsigned int max_bits;
    uint32_t rem;
    unsigned int last_weight;
    unsigned int num_syms;
    unsigned int rank_count[UTILITY_ZSTD_HUF_MAX_LOG + 2U];
    unsigned int rank_start[UTILITY_ZSTD_HUF_MAX_LOG + 2U];
    unsigned int i;

    if (src_len == 0U) {
        return -1;
    }
    hbyte = src[0];

    if (hbyte >= 128U) {
        /* Direct 4-bit weights */
        size_t need_bytes;
        num_weights = (unsigned int)hbyte - 127U;
        need_bytes = (num_weights + 1U) / 2U;
        if (1U + need_bytes > src_len || num_weights > 255U) {
            return -1;
        }
        for (i = 0U; i < num_weights; i++) {
            unsigned char b = src[1U + (i >> 1)];
            weights[i] = (i & 1U) ? (unsigned char)(b & 0x0FU) : (unsigned char)(b >> 4);
            if (weights[i] > UTILITY_ZSTD_HUF_MAX_LOG) {
                return -1;
            }
        }
        *consumed = 1U + need_bytes;
    } else {
        /* FSE-compressed Huffman weights */
        size_t fse_sz = (size_t)hbyte;
        size_t tbl_used = 0U;
        utility_zstd_fse_table_t wtbl;
        zstd_rev_br_t br;
        uint32_t st1 = 0UL;
        uint32_t st2 = 0UL;

        if (fse_sz < 2U || 1U + fse_sz > src_len) {
            return -1;
        }
        if (z_fse_read_table(src + 1U, fse_sz, &tbl_used, 12U, 6U, &wtbl) != 0) {
            return -1;
        }
        if (tbl_used >= fse_sz) {
            return -1;
        }
        if (z_rev_br_init(&br, src + 1U + tbl_used, fse_sz - tbl_used) != 0) {
            return -1;
        }
        if (z_rev_br_read(&br, wtbl.log, &st1) != 0 ||
            z_rev_br_read(&br, wtbl.log, &st2) != 0) {
            return -1;
        }

        for (;;) {
            unsigned int nb;
            uint32_t bits = 0UL;

            if (num_weights >= 255U) {
                return -1;
            }
            weights[num_weights++] = wtbl.entries[st1].symbol;
            nb = (unsigned int)wtbl.entries[st1].nb_bits;
            if ((size_t)nb > br.bits_left) {
                if (num_weights >= 255U) {
                    return -1;
                }
                weights[num_weights++] = wtbl.entries[st2].symbol;
                break;
            }
            (void)z_rev_br_read(&br, nb, &bits);
            st1 = (uint32_t)wtbl.entries[st1].base + bits;

            if (num_weights >= 255U) {
                return -1;
            }
            weights[num_weights++] = wtbl.entries[st2].symbol;
            nb = (unsigned int)wtbl.entries[st2].nb_bits;
            if ((size_t)nb > br.bits_left) {
                if (num_weights >= 255U) {
                    return -1;
                }
                weights[num_weights++] = wtbl.entries[st1].symbol;
                break;
            }
            (void)z_rev_br_read(&br, nb, &bits);
            st2 = (uint32_t)wtbl.entries[st2].base + bits;
        }

        *consumed = 1U + fse_sz;
    }

    if (num_weights == 0U || num_weights > 255U) {
        return -1;
    }
    for (i = 0U; i < num_weights; i++) {
        if (weights[i] > UTILITY_ZSTD_HUF_MAX_LOG) {
            return -1;
        }
        if (weights[i] > 0U) {
            weight_sum += 1UL << (weights[i] - 1U);
        }
    }
    if (weight_sum == 0UL) {
        return -1;
    }
    max_bits = z_highbit32(weight_sum) + 1U;
    if (max_bits > UTILITY_ZSTD_HUF_MAX_LOG) {
        return -1;
    }
    rem = (1UL << max_bits) - weight_sum;
    if (rem == 0UL || (rem & (rem - 1UL)) != 0UL) {
        return -1;
    }
    last_weight = z_highbit32(rem) + 1U;
    weights[num_weights] = (unsigned char)last_weight;
    num_syms = num_weights + 1U;

    memset(rank_count, 0, sizeof(rank_count));
    for (i = 0U; i < num_syms; i++) {
        if (weights[i] > 0U) {
            rank_count[weights[i]]++;
        }
    }
    rank_start[1] = 0U;
    for (i = 1U; i <= max_bits; i++) {
        rank_start[i + 1U] = rank_start[i] + (rank_count[i] << (i - 1U));
    }
    if (rank_start[max_bits + 1U] != (1U << max_bits)) {
        return -1;
    }

    for (i = 0U; i < num_syms; i++) {
        unsigned int w = (unsigned int)weights[i];
        if (w > 0U) {
            unsigned int span = 1U << (w - 1U);
            unsigned int nb = max_bits + 1U - w;
            unsigned int start = rank_start[w];
            unsigned int j;
            for (j = 0U; j < span; j++) {
                htbl->entries[start + j].symbol = (unsigned char)i;
                htbl->entries[start + j].nb_bits = (unsigned char)nb;
            }
            rank_start[w] += span;
        }
    }

    htbl->max_bits = max_bits;
    htbl->ready = 1;
    return 0;
}

static int z_huf_decode_stream(
    const utility_zstd_huf_table_t *htbl,
    const unsigned char            *src,
    size_t                          src_len,
    unsigned char                  *dst,
    size_t                          dst_len
) {
    zstd_rev_br_t br;
    size_t i;

    if (!htbl->ready || z_rev_br_init(&br, src, src_len) != 0) {
        return -1;
    }
    for (i = 0U; i < dst_len; i++) {
        uint32_t peek = z_rev_br_peek_pad(&br, htbl->max_bits);
        unsigned int nb = (unsigned int)htbl->entries[peek].nb_bits;
        if (nb == 0U || (size_t)nb > br.bits_left) {
            return -1;
        }
        dst[i] = htbl->entries[peek].symbol;
        br.bits_left -= (size_t)nb;
    }
    if (br.bits_left != 0U) {
        return -1;
    }
    return 0;
}

/* --- 8. Sliding Window Ring Buffer Helpers --- */

static void z_win_put(utility_zstd_dec_t *s, unsigned char b) {
    if (s->win_size > 0U) {
        s->win_buf[s->win_pos++] = b;
        if (s->win_pos >= s->win_size) {
            s->win_pos = 0U;
        }
    }
    s->win_total++;
}

static unsigned char z_win_peek(const utility_zstd_dec_t *s, size_t offset) {
    size_t idx;
    if (offset <= s->win_pos) {
        idx = s->win_pos - offset;
    } else {
        idx = s->win_size + s->win_pos - offset;
    }
    return s->win_buf[idx];
}

/* --- 9. Compressed Block Decoder (Literals + Sequences) --- */

static int z_decode_compressed_block(utility_zstd_dec_t *s) {
    const unsigned char *src = s->comp_buf;
    size_t src_len = s->blk_size;
    size_t pos = 0U;
    size_t lit_len = 0U;
    size_t num_seq = 0U;
    size_t out_len = 0U;
    size_t lit_pos = 0U;

    if (src_len == 0U) {
        return -1;
    }

    /* 9A. Literals Section */
    {
        unsigned char b0 = src[pos];
        unsigned int ltype = (unsigned int)(b0 & 3U);
        unsigned int sfmt = (unsigned int)((b0 >> 2) & 3U);

        if (ltype == 0U || ltype == 1U) {
            /* Raw or RLE literals */
            size_t regen = 0U;
            if (sfmt == 0U || sfmt == 2U) {
                regen = (size_t)(b0 >> 3);
                pos += 1U;
            } else if (sfmt == 1U) {
                if (pos + 2U > src_len) return -1;
                regen = (size_t)((b0 >> 4) | ((unsigned int)src[pos + 1U] << 4));
                pos += 2U;
            } else {
                if (pos + 3U > src_len) return -1;
                regen = (size_t)((b0 >> 4) |
                                 ((unsigned int)src[pos + 1U] << 4) |
                                 ((unsigned int)src[pos + 2U] << 12));
                pos += 3U;
            }
            if (regen > s->block_max_size) {
                return -1;
            }
            if (ltype == 0U) {
                if (pos + regen > src_len) return -1;
                memcpy(s->lit_buf, src + pos, regen);
                pos += regen;
            } else {
                if (pos + 1U > src_len) return -1;
                memset(s->lit_buf, (int)src[pos], regen);
                pos += 1U;
            }
            lit_len = regen;
        } else {
            /* Compressed (2) or Treeless (3) Huffman literals */
            size_t regen = 0U;
            size_t comp_sz = 0U;
            int four_streams = (sfmt != 0U) ? 1 : 0;
            size_t stream_start;
            size_t stream_end;

            if (sfmt == 0U || sfmt == 1U) {
                uint32_t v;
                if (pos + 3U > src_len) return -1;
                v = (uint32_t)src[pos] |
                    ((uint32_t)src[pos + 1U] << 8) |
                    ((uint32_t)src[pos + 2U] << 16);
                regen = (size_t)((v >> 4) & 0x3FFUL);
                comp_sz = (size_t)((v >> 14) & 0x3FFUL);
                pos += 3U;
            } else if (sfmt == 2U) {
                uint32_t v;
                if (pos + 4U > src_len) return -1;
                v = z_le32(src + pos);
                regen = (size_t)((v >> 4) & 0x3FFFUL);
                comp_sz = (size_t)((v >> 18) & 0x3FFFUL);
                pos += 4U;
            } else {
                if (pos + 5U > src_len) return -1;
                regen = (size_t)((src[pos] >> 4) |
                                 ((uint32_t)src[pos + 1U] << 4) |
                                 (((uint32_t)(src[pos + 2U] & 0x3FU)) << 12));
                comp_sz = (size_t)((src[pos + 2U] >> 6) |
                                   ((uint32_t)src[pos + 3U] << 2) |
                                   ((uint32_t)src[pos + 4U] << 10));
                pos += 5U;
            }

            if (regen > s->block_max_size || pos + comp_sz > src_len) {
                return -1;
            }
            stream_start = pos;
            stream_end = pos + comp_sz;

            if (ltype == 2U) {
                size_t tree_used = 0U;
                if (z_huf_read_table(src + stream_start, comp_sz, &tree_used, &s->huf_tbl) != 0) {
                    return -1;
                }
                stream_start += tree_used;
            } else if (!s->huf_tbl.ready) {
                return -1;
            }

            if (stream_start > stream_end) {
                return -1;
            }

            if (!four_streams) {
                if (z_huf_decode_stream(&s->huf_tbl,
                                        src + stream_start,
                                        stream_end - stream_start,
                                        s->lit_buf,
                                        regen) != 0) {
                    return -1;
                }
            } else {
                size_t data_sz = stream_end - stream_start;
                size_t sz1, sz2, sz3, sz4;
                size_t r1, r4;
                const unsigned char *p = src + stream_start;
                if (data_sz < 6U || regen < 6U) {
                    return -1;
                }
                sz1 = (size_t)z_le16(p);
                sz2 = (size_t)z_le16(p + 2U);
                sz3 = (size_t)z_le16(p + 4U);
                if (6U + sz1 + sz2 + sz3 > data_sz) {
                    return -1;
                }
                sz4 = data_sz - 6U - sz1 - sz2 - sz3;
                r1 = (regen + 3U) / 4U;
                if (r1 * 3U > regen) {
                    return -1;
                }
                r4 = regen - r1 * 3U;
                p += 6U;
                if (z_huf_decode_stream(&s->huf_tbl, p, sz1, s->lit_buf, r1) != 0) return -1;
                p += sz1;
                if (z_huf_decode_stream(&s->huf_tbl, p, sz2, s->lit_buf + r1, r1) != 0) return -1;
                p += sz2;
                if (z_huf_decode_stream(&s->huf_tbl, p, sz3, s->lit_buf + r1 * 2U, r1) != 0) return -1;
                p += sz3;
                if (z_huf_decode_stream(&s->huf_tbl, p, sz4, s->lit_buf + r1 * 3U, r4) != 0) return -1;
            }

            pos = stream_end;
            lit_len = regen;
        }
    }

    /* 9B. Sequences Section Header */
    if (pos >= src_len) {
        return -1;
    }
    {
        unsigned char b0 = src[pos++];
        if (b0 == 0U) {
            num_seq = 0U;
        } else if (b0 < 128U) {
            num_seq = (size_t)b0;
        } else if (b0 < 255U) {
            if (pos >= src_len) return -1;
            num_seq = (((size_t)(b0 - 128U)) << 8) + (size_t)src[pos++];
        } else {
            if (pos + 2U > src_len) return -1;
            num_seq = (size_t)z_le16(src + pos) + 0x7F00U;
            pos += 2U;
        }
    }

    if (num_seq > 0U) {
        unsigned char modes;
        unsigned int ll_mode, of_mode, ml_mode;
        zstd_rev_br_t br;
        uint32_t ll_st = 0UL;
        uint32_t of_st = 0UL;
        uint32_t ml_st = 0UL;
        size_t i;

        if (pos >= src_len) return -1;
        modes = src[pos++];
        if ((modes & 3U) != 0U) {
            return -1; /* Reserved bits MUST be 0 */
        }
        ll_mode = (unsigned int)((modes >> 6) & 3U);
        of_mode = (unsigned int)((modes >> 4) & 3U);
        ml_mode = (unsigned int)((modes >> 2) & 3U);

        /* Load LL table */
        if (ll_mode == 0U) {
            if (z_fse_build_table(&s->ll_tbl, k_ll_default_norm, 35U, 6U) != 0) return -1;
        } else if (ll_mode == 1U) {
            if (pos >= src_len || src[pos] > 35U) return -1;
            z_fse_build_rle(&s->ll_tbl, src[pos++]);
        } else if (ll_mode == 2U) {
            size_t used = 0U;
            if (z_fse_read_table(src + pos, src_len - pos, &used, 35U, 9U, &s->ll_tbl) != 0) return -1;
            pos += used;
        } else if (!s->ll_tbl.ready) {
            return -1;
        }

        /* Load OF table */
        if (of_mode == 0U) {
            if (z_fse_build_table(&s->of_tbl, k_of_default_norm, 28U, 5U) != 0) return -1;
        } else if (of_mode == 1U) {
            if (pos >= src_len || src[pos] > 31U) return -1;
            z_fse_build_rle(&s->of_tbl, src[pos++]);
        } else if (of_mode == 2U) {
            size_t used = 0U;
            if (z_fse_read_table(src + pos, src_len - pos, &used, 31U, 8U, &s->of_tbl) != 0) return -1;
            pos += used;
        } else if (!s->of_tbl.ready) {
            return -1;
        }

        /* Load ML table */
        if (ml_mode == 0U) {
            if (z_fse_build_table(&s->ml_tbl, k_ml_default_norm, 52U, 6U) != 0) return -1;
        } else if (ml_mode == 1U) {
            if (pos >= src_len || src[pos] > 52U) return -1;
            z_fse_build_rle(&s->ml_tbl, src[pos++]);
        } else if (ml_mode == 2U) {
            size_t used = 0U;
            if (z_fse_read_table(src + pos, src_len - pos, &used, 52U, 9U, &s->ml_tbl) != 0) return -1;
            pos += used;
        } else if (!s->ml_tbl.ready) {
            return -1;
        }

        if (pos >= src_len) return -1;
        if (z_rev_br_init(&br, src + pos, src_len - pos) != 0) return -1;

        /* Initial FSE states: LL, OF, ML */
        if (z_rev_br_read(&br, s->ll_tbl.log, &ll_st) != 0 ||
            z_rev_br_read(&br, s->of_tbl.log, &of_st) != 0 ||
            z_rev_br_read(&br, s->ml_tbl.log, &ml_st) != 0) {
            return -1;
        }

        for (i = 0U; i < num_seq; i++) {
            unsigned int ll_code = (unsigned int)s->ll_tbl.entries[ll_st].symbol;
            unsigned int of_code = (unsigned int)s->of_tbl.entries[of_st].symbol;
            unsigned int ml_code = (unsigned int)s->ml_tbl.entries[ml_st].symbol;
            uint32_t of_extra = 0UL;
            uint32_t ml_extra = 0UL;
            uint32_t ll_extra = 0UL;
            uint32_t offset_val;
            uint32_t ml;
            uint32_t ll;
            uint32_t actual_off;
            uint32_t k;

            if (ll_code > 35U || of_code > 31U || ml_code > 52U) {
                return -1;
            }

            /* Extra bits MUST be read in order: OF, ML, LL */
            if (z_rev_br_read(&br, of_code, &of_extra) != 0 ||
                z_rev_br_read(&br, (unsigned int)k_ml_bits[ml_code], &ml_extra) != 0 ||
                z_rev_br_read(&br, (unsigned int)k_ll_bits[ll_code], &ll_extra) != 0) {
                return -1;
            }

            offset_val = (1UL << of_code) + of_extra;
            ml = k_ml_base[ml_code] + ml_extra;
            ll = k_ll_base[ll_code] + ll_extra;

            /* Update FSE states for next sequence in order: LL, ML, OF */
            if (i + 1U < num_seq) {
                uint32_t b_ll = 0UL, b_ml = 0UL, b_of = 0UL;
                if (z_rev_br_read(&br, (unsigned int)s->ll_tbl.entries[ll_st].nb_bits, &b_ll) != 0 ||
                    z_rev_br_read(&br, (unsigned int)s->ml_tbl.entries[ml_st].nb_bits, &b_ml) != 0 ||
                    z_rev_br_read(&br, (unsigned int)s->of_tbl.entries[of_st].nb_bits, &b_of) != 0) {
                    return -1;
                }
                ll_st = (uint32_t)s->ll_tbl.entries[ll_st].base + b_ll;
                ml_st = (uint32_t)s->ml_tbl.entries[ml_st].base + b_ml;
                of_st = (uint32_t)s->of_tbl.entries[of_st].base + b_of;
            }

            /* Resolve repeat offsets (RFC 8878 3.1.1.5) */
            if (of_code > 1U) {
                actual_off = offset_val - 3UL;
                s->rep[2] = s->rep[1];
                s->rep[1] = s->rep[0];
                s->rep[0] = actual_off;
            } else {
                if (ll > 0UL) {
                    if (offset_val == 1UL) {
                        actual_off = s->rep[0];
                    } else if (offset_val == 2UL) {
                        actual_off = s->rep[1];
                        s->rep[1] = s->rep[0];
                        s->rep[0] = actual_off;
                    } else {
                        actual_off = s->rep[2];
                        s->rep[2] = s->rep[1];
                        s->rep[1] = s->rep[0];
                        s->rep[0] = actual_off;
                    }
                } else {
                    if (offset_val == 1UL) {
                        actual_off = s->rep[1];
                        s->rep[1] = s->rep[0];
                        s->rep[0] = actual_off;
                    } else if (offset_val == 2UL) {
                        actual_off = s->rep[2];
                        s->rep[2] = s->rep[1];
                        s->rep[1] = s->rep[0];
                        s->rep[0] = actual_off;
                    } else {
                        if (s->rep[0] <= 1UL) {
                            return -1;
                        }
                        actual_off = s->rep[0] - 1UL;
                        s->rep[2] = s->rep[1];
                        s->rep[1] = s->rep[0];
                        s->rep[0] = actual_off;
                    }
                }
            }

            if ((size_t)ll > lit_len - lit_pos ||
                out_len + (size_t)ll > s->block_max_size) {
                return -1;
            }
            for (k = 0UL; k < ll; k++) {
                unsigned char b = s->lit_buf[lit_pos++];
                s->out_blk_buf[out_len++] = b;
                z_win_put(s, b);
            }

            if (actual_off == 0UL ||
                (uint64_t)actual_off > s->win_total ||
                (size_t)actual_off > s->win_size ||
                out_len + (size_t)ml > s->block_max_size) {
                return -1;
            }
            for (k = 0UL; k < ml; k++) {
                unsigned char b = z_win_peek(s, (size_t)actual_off);
                s->out_blk_buf[out_len++] = b;
                z_win_put(s, b);
            }
        }

        if (br.bits_left != 0U) {
            return -1;
        }
    } else if (pos != src_len) {
        return -1;
    }

    /* Copy any remaining trailing literals */
    {
        size_t rem_lit = lit_len - lit_pos;
        size_t k;
        if (out_len + rem_lit > s->block_max_size) {
            return -1;
        }
        for (k = 0U; k < rem_lit; k++) {
            unsigned char b = s->lit_buf[lit_pos++];
            s->out_blk_buf[out_len++] = b;
            z_win_put(s, b);
        }
    }

    s->out_blk_len = out_len;
    s->out_blk_rd = 0U;
    return 0;
}

/* --- 10. Streaming ZSTD Frame State Machine --- */

enum {
    ZS_ST_MAGIC = 0,
    ZS_ST_SKIP_SIZE,
    ZS_ST_SKIP_DATA,
    ZS_ST_FHD,
    ZS_ST_HDR_REST,
    ZS_ST_BLK_HDR,
    ZS_ST_BLK_RAW,
    ZS_ST_BLK_RLE_BYTE,
    ZS_ST_BLK_RLE_EMIT,
    ZS_ST_BLK_COMP_FILL,
    ZS_ST_BLK_COMP_DRAIN,
    ZS_ST_CHECKSUM,
    ZS_ST_DONE,
    ZS_ST_ERROR
};

static int z_ensure_block_bufs(utility_zstd_dec_t *s) {
    if (!s->comp_buf) {
        s->comp_buf = (unsigned char *)malloc(UTILITY_ZSTD_MAX_BLOCK_SIZE);
        if (!s->comp_buf) return -1;
    }
    if (!s->lit_buf) {
        s->lit_buf = (unsigned char *)malloc(UTILITY_ZSTD_MAX_BLOCK_SIZE);
        if (!s->lit_buf) return -1;
    }
    if (!s->out_blk_buf) {
        s->out_blk_buf = (unsigned char *)malloc(UTILITY_ZSTD_MAX_BLOCK_SIZE);
        if (!s->out_blk_buf) return -1;
    }
    return 0;
}

static int z_ensure_window(utility_zstd_dec_t *s, uint64_t win_sz) {
    size_t alloc_sz;
    if (win_sz > s->max_window_bytes) {
        return -2; /* Unsupported / OOM cap exceeded */
    }
    alloc_sz = (win_sz < (uint64_t)4096U) ? 4096U : (size_t)win_sz;
    if (alloc_sz > s->win_alloc) {
        unsigned char *nw = (unsigned char *)malloc(alloc_sz);
        if (!nw) {
            return -1;
        }
        free(s->win_buf);
        s->win_buf = nw;
        s->win_alloc = alloc_sz;
    }
    s->win_size = alloc_sz;
    s->win_pos = 0U;
    s->win_total = 0;
    return 0;
}

void utility_zstd_dec_init(utility_zstd_dec_t *s, uint64_t max_window_bytes) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->max_window_bytes = (max_window_bytes == 0 || max_window_bytes > UTILITY_ZSTD_MAX_WINDOW)
                          ? UTILITY_ZSTD_MAX_WINDOW : max_window_bytes;
    s->state = ZS_ST_MAGIC;
}

void utility_zstd_dec_destroy(utility_zstd_dec_t *s) {
    if (!s) {
        return;
    }
    free(s->comp_buf);
    free(s->lit_buf);
    free(s->out_blk_buf);
    free(s->win_buf);
    s->comp_buf = NULL;
    s->lit_buf = NULL;
    s->out_blk_buf = NULL;
    s->win_buf = NULL;
    s->win_alloc = 0U;
}

static void z_after_block(utility_zstd_dec_t *s) {
    if (s->last_block) {
        if (s->has_checksum) {
            s->chk_pos = 0U;
            s->state = ZS_ST_CHECKSUM;
        } else {
            if (s->has_fcs && s->frame_out_bytes != s->fcs_expect) {
                s->state = ZS_ST_ERROR;
            } else {
                s->got_any_frame = 1;
                s->hdr_pos = 0U;
                s->state = ZS_ST_MAGIC;
            }
        }
    } else {
        s->bhdr_pos = 0U;
        s->state = ZS_ST_BLK_HDR;
    }
}

utility_zstd_status_t utility_zstd_dec_step(
    utility_zstd_dec_t  *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
) {
    size_t in_pos = 0U;
    size_t out_pos = 0U;
    utility_zstd_status_t rc = UTILITY_ZSTD_OK;

    if (in_consumed) *in_consumed = 0U;
    if (out_produced) *out_produced = 0U;
    if (!s || (!in_buf && in_len > 0U) || (!out_buf && out_cap > 0U)) {
        return UTILITY_ZSTD_ERR_INVAL;
    }

    for (;;) {
        switch (s->state) {
            case ZS_ST_MAGIC:
                if (s->hdr_pos == 0U && in_pos >= in_len) {
                    if (finish) {
                        if (s->got_any_frame) {
                            s->state = ZS_ST_DONE;
                            rc = UTILITY_ZSTD_STREAM_END;
                            goto done;
                        }
                        rc = UTILITY_ZSTD_ERR_TRUNCATED;
                        goto done;
                    }
                    rc = UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                while (s->hdr_pos < 4U && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < 4U) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                {
                    uint32_t magic = z_le32(s->hdr_buf);
                    if (magic == 0xFD2FB528UL) {
                        s->state = ZS_ST_FHD;
                    } else if ((magic & 0xFFFFFFF0UL) == 0x184D2A50UL) {
                        s->hdr_pos = 0U;
                        s->state = ZS_ST_SKIP_SIZE;
                    } else {
                        s->state = ZS_ST_ERROR;
                        rc = UTILITY_ZSTD_ERR_CORRUPT;
                        goto done;
                    }
                }
                break;

            case ZS_ST_SKIP_SIZE:
                while (s->hdr_pos < 4U && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < 4U) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                s->skip_rem = (uint64_t)z_le32(s->hdr_buf);
                s->state = ZS_ST_SKIP_DATA;
                break;

            case ZS_ST_SKIP_DATA:
                while (s->skip_rem > 0 && in_pos < in_len) {
                    uint64_t avail = (uint64_t)(in_len - in_pos);
                    uint64_t take = (avail < s->skip_rem) ? avail : s->skip_rem;
                    in_pos += (size_t)take;
                    s->skip_rem -= take;
                }
                if (s->skip_rem > 0) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                s->got_any_frame = 1;
                s->hdr_pos = 0U;
                s->state = ZS_ST_MAGIC;
                break;

            case ZS_ST_FHD: {
                unsigned char fhd;
                unsigned int fcs_flag;
                unsigned int did_flag;
                unsigned int wd_sz;
                unsigned int did_sz;
                unsigned int fcs_sz;

                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                fhd = in_buf[in_pos++];
                if ((fhd & 0x08U) != 0U) {
                    s->state = ZS_ST_ERROR;
                    rc = UTILITY_ZSTD_ERR_CORRUPT;
                    goto done;
                }
                s->fhd = fhd;
                s->single_segment = (fhd & 0x20U) ? 1 : 0;
                s->has_checksum = (fhd & 0x04U) ? 1 : 0;
                fcs_flag = (unsigned int)((fhd >> 6) & 3U);
                did_flag = (unsigned int)(fhd & 3U);

                wd_sz = s->single_segment ? 0U : 1U;
                did_sz = (did_flag == 0U) ? 0U : (did_flag == 1U ? 1U : (did_flag == 2U ? 2U : 4U));
                if (fcs_flag == 0U) {
                    fcs_sz = s->single_segment ? 1U : 0U;
                } else if (fcs_flag == 1U) {
                    fcs_sz = 2U;
                } else if (fcs_flag == 2U) {
                    fcs_sz = 4U;
                } else {
                    fcs_sz = 8U;
                }

                s->hdr_need = wd_sz + did_sz + fcs_sz;
                s->hdr_pos = 0U;
                s->state = ZS_ST_HDR_REST;
                break;
            }

            case ZS_ST_HDR_REST: {
                unsigned int p = 0U;
                unsigned int fcs_flag = (unsigned int)((s->fhd >> 6) & 3U);
                unsigned int did_flag = (unsigned int)(s->fhd & 3U);
                uint32_t dict_id = 0UL;
                int wrc;

                while (s->hdr_pos < s->hdr_need && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < s->hdr_need) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }

                if (!s->single_segment) {
                    unsigned char wd = s->hdr_buf[p++];
                    unsigned int exp = (unsigned int)(wd >> 3);
                    unsigned int mant = (unsigned int)(wd & 7U);
                    unsigned int wlog = 10U + exp;
                    uint64_t wbase;
                    if (wlog > 31U) {
                        s->state = ZS_ST_ERROR;
                        rc = UTILITY_ZSTD_ERR_UNSUPPORTED;
                        goto done;
                    }
                    wbase = ((uint64_t)1U) << wlog;
                    s->window_size = wbase + (wbase >> 3) * (uint64_t)mant;
                }

                if (did_flag == 1U) {
                    dict_id = (uint32_t)s->hdr_buf[p++];
                } else if (did_flag == 2U) {
                    dict_id = (uint32_t)z_le16(s->hdr_buf + p);
                    p += 2U;
                } else if (did_flag == 3U) {
                    dict_id = z_le32(s->hdr_buf + p);
                    p += 4U;
                }
                if (dict_id != 0UL) {
                    s->state = ZS_ST_ERROR;
                    rc = UTILITY_ZSTD_ERR_UNSUPPORTED;
                    goto done;
                }

                s->has_fcs = 0;
                s->fcs_expect = 0;
                if (fcs_flag == 0U && s->single_segment) {
                    s->has_fcs = 1;
                    s->fcs_expect = (uint64_t)s->hdr_buf[p++];
                } else if (fcs_flag == 1U) {
                    s->has_fcs = 1;
                    s->fcs_expect = (uint64_t)z_le16(s->hdr_buf + p) + (uint64_t)256U;
                    p += 2U;
                } else if (fcs_flag == 2U) {
                    s->has_fcs = 1;
                    s->fcs_expect = (uint64_t)z_le32(s->hdr_buf + p);
                    p += 4U;
                } else if (fcs_flag == 3U) {
                    s->has_fcs = 1;
                    s->fcs_expect = z_le64(s->hdr_buf + p);
                    p += 8U;
                }

                if (s->single_segment) {
                    s->window_size = s->fcs_expect;
                }
                if (s->window_size > s->max_window_bytes) {
                    s->state = ZS_ST_ERROR;
                    rc = UTILITY_ZSTD_ERR_UNSUPPORTED;
                    goto done;
                }
                wrc = z_ensure_window(s, s->window_size);
                if (wrc != 0) {
                    s->state = ZS_ST_ERROR;
                    rc = (wrc == -2) ? UTILITY_ZSTD_ERR_UNSUPPORTED : UTILITY_ZSTD_ERR_NOMEM;
                    goto done;
                }

                s->block_max_size = (s->window_size < (uint64_t)UTILITY_ZSTD_MAX_BLOCK_SIZE &&
                                     s->window_size > 0)
                                    ? (size_t)s->window_size
                                    : (size_t)UTILITY_ZSTD_MAX_BLOCK_SIZE;
                /* For single_segment with FCS==0, block_max_size = 0 (empty block only) */
                if (s->single_segment && s->fcs_expect == 0) {
                    s->block_max_size = 0U;
                }

                s->frame_out_bytes = 0;
                s->rep[0] = 1UL;
                s->rep[1] = 4UL;
                s->rep[2] = 8UL;
                s->huf_tbl.ready = 0;
                s->ll_tbl.ready = 0;
                s->of_tbl.ready = 0;
                s->ml_tbl.ready = 0;
                utility_xxh64_init(&s->xxh, 0);

                s->bhdr_pos = 0U;
                s->state = ZS_ST_BLK_HDR;
                break;
            }

            case ZS_ST_BLK_HDR:
                while (s->bhdr_pos < 3U && in_pos < in_len) {
                    s->bhdr[s->bhdr_pos++] = in_buf[in_pos++];
                }
                if (s->bhdr_pos < 3U) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                {
                    uint32_t bh = (uint32_t)s->bhdr[0] |
                                  ((uint32_t)s->bhdr[1] << 8) |
                                  ((uint32_t)s->bhdr[2] << 16);
                    s->last_block = (int)(bh & 1UL);
                    s->blk_type = (unsigned int)((bh >> 1) & 3UL);
                    s->blk_size = (size_t)(bh >> 3);
                    s->blk_pos = 0U;

                    if (s->blk_type == 3U || s->blk_size > UTILITY_ZSTD_MAX_BLOCK_SIZE) {
                        s->state = ZS_ST_ERROR;
                        rc = UTILITY_ZSTD_ERR_CORRUPT;
                        goto done;
                    }
                    if (s->blk_type == 0U) {
                        if (s->blk_size > s->block_max_size) {
                            s->state = ZS_ST_ERROR;
                            rc = UTILITY_ZSTD_ERR_CORRUPT;
                            goto done;
                        }
                        s->state = ZS_ST_BLK_RAW;
                    } else if (s->blk_type == 1U) {
                        if (s->blk_size > s->block_max_size) {
                            s->state = ZS_ST_ERROR;
                            rc = UTILITY_ZSTD_ERR_CORRUPT;
                            goto done;
                        }
                        s->state = ZS_ST_BLK_RLE_BYTE;
                    } else {
                        if (z_ensure_block_bufs(s) != 0) {
                            s->state = ZS_ST_ERROR;
                            rc = UTILITY_ZSTD_ERR_NOMEM;
                            goto done;
                        }
                        s->state = ZS_ST_BLK_COMP_FILL;
                    }
                }
                break;

            case ZS_ST_BLK_RAW:
                while (s->blk_pos < s->blk_size) {
                    size_t avail_in = in_len - in_pos;
                    size_t avail_out = out_cap - out_pos;
                    size_t rem = s->blk_size - s->blk_pos;
                    size_t take;
                    size_t k;

                    if (avail_out == 0U) {
                        rc = UTILITY_ZSTD_OUT_FULL;
                        goto done;
                    }
                    if (avail_in == 0U) {
                        rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                        goto done;
                    }
                    take = rem;
                    if (avail_in < take) take = avail_in;
                    if (avail_out < take) take = avail_out;

                    memcpy(out_buf + out_pos, in_buf + in_pos, take);
                    if (s->has_checksum) {
                        utility_xxh64_update(&s->xxh, in_buf + in_pos, take);
                    }
                    for (k = 0U; k < take; k++) {
                        z_win_put(s, in_buf[in_pos + k]);
                    }
                    in_pos += take;
                    out_pos += take;
                    s->blk_pos += take;
                    s->frame_out_bytes += (uint64_t)take;
                }
                z_after_block(s);
                if (s->state == ZS_ST_ERROR) {
                    rc = UTILITY_ZSTD_ERR_CORRUPT;
                    goto done;
                }
                break;

            case ZS_ST_BLK_RLE_BYTE:
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                s->rle_byte = in_buf[in_pos++];
                s->state = ZS_ST_BLK_RLE_EMIT;
                break;

            case ZS_ST_BLK_RLE_EMIT:
                while (s->blk_pos < s->blk_size) {
                    size_t avail_out = out_cap - out_pos;
                    size_t rem = s->blk_size - s->blk_pos;
                    size_t take;
                    size_t k;

                    if (avail_out == 0U) {
                        rc = UTILITY_ZSTD_OUT_FULL;
                        goto done;
                    }
                    take = (rem < avail_out) ? rem : avail_out;
                    memset(out_buf + out_pos, (int)s->rle_byte, take);
                    if (s->has_checksum) {
                        utility_xxh64_update(&s->xxh, out_buf + out_pos, take);
                    }
                    for (k = 0U; k < take; k++) {
                        z_win_put(s, s->rle_byte);
                    }
                    out_pos += take;
                    s->blk_pos += take;
                    s->frame_out_bytes += (uint64_t)take;
                }
                z_after_block(s);
                if (s->state == ZS_ST_ERROR) {
                    rc = UTILITY_ZSTD_ERR_CORRUPT;
                    goto done;
                }
                break;

            case ZS_ST_BLK_COMP_FILL:
                while (s->blk_pos < s->blk_size && in_pos < in_len) {
                    size_t avail = in_len - in_pos;
                    size_t need = s->blk_size - s->blk_pos;
                    size_t take = (avail < need) ? avail : need;
                    memcpy(s->comp_buf + s->blk_pos, in_buf + in_pos, take);
                    s->blk_pos += take;
                    in_pos += take;
                }
                if (s->blk_pos < s->blk_size) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                if (z_decode_compressed_block(s) != 0) {
                    s->state = ZS_ST_ERROR;
                    rc = UTILITY_ZSTD_ERR_CORRUPT;
                    goto done;
                }
                if (s->has_checksum && s->out_blk_len > 0U) {
                    utility_xxh64_update(&s->xxh, s->out_blk_buf, s->out_blk_len);
                }
                s->frame_out_bytes += (uint64_t)s->out_blk_len;
                s->state = ZS_ST_BLK_COMP_DRAIN;
                break;

            case ZS_ST_BLK_COMP_DRAIN:
                while (s->out_blk_rd < s->out_blk_len) {
                    size_t avail_out = out_cap - out_pos;
                    size_t rem = s->out_blk_len - s->out_blk_rd;
                    size_t take;
                    if (avail_out == 0U) {
                        rc = UTILITY_ZSTD_OUT_FULL;
                        goto done;
                    }
                    take = (rem < avail_out) ? rem : avail_out;
                    memcpy(out_buf + out_pos, s->out_blk_buf + s->out_blk_rd, take);
                    out_pos += take;
                    s->out_blk_rd += take;
                }
                z_after_block(s);
                if (s->state == ZS_ST_ERROR) {
                    rc = UTILITY_ZSTD_ERR_CORRUPT;
                    goto done;
                }
                break;

            case ZS_ST_CHECKSUM:
                while (s->chk_pos < 4U && in_pos < in_len) {
                    s->chk_buf[s->chk_pos++] = in_buf[in_pos++];
                }
                if (s->chk_pos < 4U) {
                    rc = finish ? UTILITY_ZSTD_ERR_TRUNCATED : UTILITY_ZSTD_NEED_INPUT;
                    goto done;
                }
                {
                    uint32_t want = z_le32(s->chk_buf);
                    uint32_t got = (uint32_t)(utility_xxh64_final(&s->xxh) & 0xFFFFFFFFUL);
                    if (want != got) {
                        s->state = ZS_ST_ERROR;
                        rc = UTILITY_ZSTD_ERR_CHECKSUM;
                        goto done;
                    }
                    if (s->has_fcs && s->frame_out_bytes != s->fcs_expect) {
                        s->state = ZS_ST_ERROR;
                        rc = UTILITY_ZSTD_ERR_CORRUPT;
                        goto done;
                    }
                }
                s->got_any_frame = 1;
                s->hdr_pos = 0U;
                s->state = ZS_ST_MAGIC;
                break;

            case ZS_ST_DONE:
                rc = UTILITY_ZSTD_STREAM_END;
                goto done;

            default:
                rc = UTILITY_ZSTD_ERR_CORRUPT;
                goto done;
        }
    }

done:
    if (in_consumed) *in_consumed = in_pos;
    if (out_produced) *out_produced = out_pos;
    return rc;
}

/* --- 11. Spec-Valid Streaming RFC 8878 ZSTD Packer (Raw/RLE + xxHash64) --- */

enum {
    ZS_ENC_INIT = 0,
    ZS_ENC_RUN,
    ZS_ENC_DONE
};

static void z_enc_push(utility_zstd_enc_t *s, const unsigned char *data, size_t len) {
    if (s->out_wr + len <= sizeof(s->out_buf)) {
        memcpy(s->out_buf + s->out_wr, data, len);
        s->out_wr += len;
    }
}

static void z_enc_flush_block(utility_zstd_enc_t *s, int is_last) {
    size_t len = s->in_len;
    int is_rle = 0;
    unsigned char bhdr[3];
    uint32_t hval;

    if (len >= 4U) {
        size_t i;
        unsigned char first = s->in_buf[0];
        is_rle = 1;
        for (i = 1U; i < len; i++) {
            if (s->in_buf[i] != first) {
                is_rle = 0;
                break;
            }
        }
    }

    if (len > 0U) {
        utility_xxh64_update(&s->xxh, s->in_buf, len);
    }

    if (is_rle) {
        /* Block_Type = 1 (RLE) */
        hval = ((uint32_t)len << 3) | (1UL << 1) | (uint32_t)(is_last ? 1UL : 0UL);
        bhdr[0] = (unsigned char)(hval & 0xFFU);
        bhdr[1] = (unsigned char)((hval >> 8) & 0xFFU);
        bhdr[2] = (unsigned char)((hval >> 16) & 0xFFU);
        z_enc_push(s, bhdr, 3U);
        z_enc_push(s, &s->in_buf[0], 1U);
    } else {
        /* Block_Type = 0 (Raw) */
        hval = ((uint32_t)len << 3) | (uint32_t)(is_last ? 1UL : 0UL);
        bhdr[0] = (unsigned char)(hval & 0xFFU);
        bhdr[1] = (unsigned char)((hval >> 8) & 0xFFU);
        bhdr[2] = (unsigned char)((hval >> 16) & 0xFFU);
        z_enc_push(s, bhdr, 3U);
        if (len > 0U) {
            z_enc_push(s, s->in_buf, len);
        }
    }

    s->in_len = 0U;
}

void utility_zstd_enc_init(utility_zstd_enc_t *s) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    utility_xxh64_init(&s->xxh, 0);
    s->state = ZS_ENC_INIT;
}

utility_zstd_status_t utility_zstd_enc_step(
    utility_zstd_enc_t  *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
) {
    size_t in_pos = 0U;
    size_t out_pos = 0U;

    if (in_consumed) *in_consumed = 0U;
    if (out_produced) *out_produced = 0U;
    if (!s || (!in_buf && in_len > 0U) || (!out_buf && out_cap > 0U)) {
        return UTILITY_ZSTD_ERR_INVAL;
    }

    if (s->state == ZS_ENC_INIT) {
        /* Magic (28 B5 2F FD) + FHD (0x04: Content_Checksum=1) + WD (0x38: 128 KB) */
        static const unsigned char k_hdr[6] = { 0x28U, 0xB5U, 0x2FU, 0xFDU, 0x04U, 0x38U };
        z_enc_push(s, k_hdr, 6U);
        s->state = ZS_ENC_RUN;
    }

    for (;;) {
        if (s->out_wr > s->out_rd) {
            size_t avail = s->out_wr - s->out_rd;
            size_t room = out_cap - out_pos;
            size_t take = (avail < room) ? avail : room;
            if (take > 0U) {
                memcpy(out_buf + out_pos, s->out_buf + s->out_rd, take);
                s->out_rd += take;
                out_pos += take;
                if (s->out_rd == s->out_wr) {
                    s->out_rd = 0U;
                    s->out_wr = 0U;
                }
            }
            if (s->out_wr > s->out_rd) {
                if (in_consumed) *in_consumed = in_pos;
                if (out_produced) *out_produced = out_pos;
                return UTILITY_ZSTD_OUT_FULL;
            }
        }

        if (s->state == ZS_ENC_DONE) {
            if (in_consumed) *in_consumed = in_pos;
            if (out_produced) *out_produced = out_pos;
            return UTILITY_ZSTD_STREAM_END;
        }

        if (in_pos < in_len && s->in_len < UTILITY_ZSTD_MAX_BLOCK_SIZE) {
            size_t room = UTILITY_ZSTD_MAX_BLOCK_SIZE - s->in_len;
            size_t avail = in_len - in_pos;
            size_t take = (avail < room) ? avail : room;
            memcpy(s->in_buf + s->in_len, in_buf + in_pos, take);
            s->in_len += take;
            in_pos += take;
        }

        if (s->in_len == UTILITY_ZSTD_MAX_BLOCK_SIZE && !(finish && in_pos == in_len)) {
            z_enc_flush_block(s, 0);
            continue;
        }

        if (finish && in_pos == in_len) {
            unsigned char chk[4];
            uint32_t sum;
            z_enc_flush_block(s, 1);
            sum = (uint32_t)(utility_xxh64_final(&s->xxh) & 0xFFFFFFFFUL);
            z_put_le32(chk, sum);
            z_enc_push(s, chk, 4U);
            s->state = ZS_ENC_DONE;
            continue;
        }

        if (in_consumed) *in_consumed = in_pos;
        if (out_produced) *out_produced = out_pos;
        return UTILITY_ZSTD_NEED_INPUT;
    }
}

/* --- 12. Convenience FD-to-FD Wrappers --- */

static int z_write_all_fd(int fd, const unsigned char *p, size_t len) {
    size_t done = 0U;
    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

utility_error_t utility_zstd_decompress_fd(int fd_in, int fd_out) {
    utility_zstd_dec_t *dec;
    unsigned char in_buf[16384];
    unsigned char out_buf[16384];
    int eof = 0;

    if (fd_in < 0 || fd_out < 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    dec = (utility_zstd_dec_t *)malloc(sizeof(*dec));
    if (!dec) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    utility_zstd_dec_init(dec, UTILITY_ZSTD_MAX_WINDOW);

    for (;;) {
        size_t got = 0U;
        size_t off = 0U;

        if (!eof) {
            ssize_t r;
            do {
                r = read(fd_in, in_buf, sizeof(in_buf));
            } while (r < 0 && errno == EINTR);
            if (r < 0) {
                utility_zstd_dec_destroy(dec);
                free(dec);
                return UTILITY_ERROR;
            }
            got = (size_t)r;
            if (got == 0U) {
                eof = 1;
            }
        }

        for (;;) {
            size_t iu = 0U, ou = 0U;
            utility_zstd_status_t st = utility_zstd_dec_step(
                dec, in_buf + off, got - off, &iu,
                out_buf, sizeof(out_buf), &ou, eof);
            off += iu;
            if (ou > 0U) {
                if (z_write_all_fd(fd_out, out_buf, ou) != 0) {
                    utility_zstd_dec_destroy(dec);
                    free(dec);
                    return UTILITY_ERROR;
                }
            }
            if (st == UTILITY_ZSTD_STREAM_END) {
                utility_zstd_dec_destroy(dec);
                free(dec);
                return UTILITY_SUCCESS;
            }
            if (st == UTILITY_ZSTD_NEED_INPUT) {
                break;
            }
            if (st == UTILITY_ZSTD_OUT_FULL || st == UTILITY_ZSTD_OK) {
                continue;
            }
            utility_zstd_dec_destroy(dec);
            free(dec);
            if (st == UTILITY_ZSTD_ERR_CHECKSUM) return UTILITY_ERR_CHECKSUM;
            if (st == UTILITY_ZSTD_ERR_TRUNCATED) return UTILITY_ERR_TRUNCATED;
            return UTILITY_ERR_PROTOCOL;
        }
    }
}

utility_error_t utility_zstd_compress_fd(int fd_in, int fd_out, int compression_level) {
    utility_zstd_enc_t *enc;
    unsigned char in_buf[16384];
    unsigned char out_buf[16384];
    int eof = 0;

    (void)compression_level;
    if (fd_in < 0 || fd_out < 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    enc = (utility_zstd_enc_t *)malloc(sizeof(*enc));
    if (!enc) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    utility_zstd_enc_init(enc);

    for (;;) {
        size_t got = 0U;
        size_t off = 0U;

        if (!eof) {
            ssize_t r;
            do {
                r = read(fd_in, in_buf, sizeof(in_buf));
            } while (r < 0 && errno == EINTR);
            if (r < 0) {
                free(enc);
                return UTILITY_ERROR;
            }
            got = (size_t)r;
            if (got == 0U) {
                eof = 1;
            }
        }

        for (;;) {
            size_t iu = 0U, ou = 0U;
            utility_zstd_status_t st = utility_zstd_enc_step(
                enc, in_buf + off, got - off, &iu,
                out_buf, sizeof(out_buf), &ou, eof);
            off += iu;
            if (ou > 0U) {
                if (z_write_all_fd(fd_out, out_buf, ou) != 0) {
                    free(enc);
                    return UTILITY_ERROR;
                }
            }
            if (st == UTILITY_ZSTD_STREAM_END) {
                free(enc);
                return UTILITY_SUCCESS;
            }
            if (st == UTILITY_ZSTD_NEED_INPUT) {
                break;
            }
            if (st != UTILITY_ZSTD_OUT_FULL && st != UTILITY_ZSTD_OK) {
                free(enc);
                return UTILITY_ERROR;
            }
        }
    }
}
