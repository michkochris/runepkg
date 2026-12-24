/******************************************************************************
- Filename:    utility_xz.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming XZ (.xz 1.0.4) container,
               LZMA2/LZMA range decoder, x86 & ARM64 BCJ filters, CRC32 /
               CRC64-ECMA / SHA-256 verification, and spec-valid .xz packer.
               Zero external liblzma dependency; strict C89 64-bit portability.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_xz.h"
#include "utility_deflate.h"
#include <stdlib.h>
#include <string.h>

/* --- 1. Pure C89 CRC-64-ECMA (ECMA-182, reflected 0xC96C5795D7870F42) --- */

static uint64_t g_crc64_table[256];
static int      g_crc64_ready = 0;

static void crc64_init_table(void) {
    uint64_t poly = UTILITY_U64_C(0xC96C5795UL, 0xD7870F42UL);
    unsigned int i;
    int b;
    if (g_crc64_ready) {
        return;
    }
    for (i = 0U; i < 256U; i++) {
        uint64_t c = (uint64_t)i;
        for (b = 0; b < 8; b++) {
            if ((c & (uint64_t)1U) != (uint64_t)0U) {
                c = (c >> 1) ^ poly;
            } else {
                c >>= 1;
            }
        }
        g_crc64_table[i] = c;
    }
    g_crc64_ready = 1;
}

uint64_t utility_crc64_ecma_update(uint64_t crc, const unsigned char *data, size_t len) {
    size_t i;
    uint64_t c;

    if (!g_crc64_ready) {
        crc64_init_table();
    }
    if (!data || len == 0U) {
        return crc;
    }
    c = ~crc;
    for (i = 0U; i < len; i++) {
        unsigned int idx = (unsigned int)((c ^ (uint64_t)data[i]) & (uint64_t)0xFFU);
        c = g_crc64_table[idx] ^ (c >> 8);
    }
    return ~c;
}

static uint32_t xz_le32(const unsigned char p[4]) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t xz_le64(const unsigned char p[8]) {
    uint32_t lo = xz_le32(p);
    uint32_t hi = xz_le32(p + 4);
    return (((uint64_t)hi) << 32) | (uint64_t)lo;
}

static void xz_put_le32(unsigned char p[4], uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8) & 0xFFU);
    p[2] = (unsigned char)((v >> 16) & 0xFFU);
    p[3] = (unsigned char)((v >> 24) & 0xFFU);
}

static void xz_put_le64(unsigned char p[8], uint64_t v) {
    xz_put_le32(p, (uint32_t)(v & 0xFFFFFFFFUL));
    xz_put_le32(p + 4, (uint32_t)(v >> 32));
}

static size_t xz_encode_vli(unsigned char *dst, uint64_t v) {
    size_t n = 0U;
    while (v >= (uint64_t)0x80U) {
        dst[n++] = (unsigned char)((v & (uint64_t)0x7FU) | (uint64_t)0x80U);
        v >>= 7;
    }
    dst[n++] = (unsigned char)v;
    return n;
}

static int xz_decode_vli_buf(const unsigned char *buf, size_t len, size_t *pos, uint64_t *out) {
    uint64_t v = 0;
    unsigned int shift = 0U;
    unsigned int count = 0U;
    while (*pos < len && count < 9U) {
        unsigned char b = buf[(*pos)++];
        v |= ((uint64_t)(b & 0x7FU)) << shift;
        count++;
        if ((b & 0x80U) == 0U) {
            *out = v;
            return 0;
        }
        shift += 7U;
    }
    return -1;
}

/* --- 2. BCJ Branch Filters (x86 0x04 and ARM64 0x0A) --- */

static int bcj_x86_test_msbyte(unsigned char b) {
    return (b == 0x00U || b == 0xFFU) ? 1 : 0;
}

static size_t bcj_x86_decode(unsigned char *buf, size_t size, uint32_t *now_pos, uint32_t *prev_mask_p) {
    static const unsigned char mask_to_allowed[8] = { 1, 1, 1, 0, 1, 0, 0, 0 };
    static const unsigned char mask_to_bit[8]     = { 0, 1, 2, 2, 3, 3, 3, 3 };
    uint32_t prev_mask = *prev_mask_p;
    size_t prev_pos = (size_t)-1;
    size_t i = 0U;

    if (size < 5U) {
        return 0U;
    }

    while (i + 5U <= size) {
        if ((buf[i] & 0xFEU) != 0xE8U) {
            i++;
            continue;
        }
        {
            size_t dist = (prev_pos == (size_t)-1) ? (i + 1U) : (i - prev_pos);
            prev_pos = i;
            if (dist > 3U) {
                prev_mask = 0U;
            } else {
                prev_mask = (prev_mask << (dist - 1U)) & 7U;
                if (prev_mask != 0U) {
                    unsigned char b = buf[i + 4U - mask_to_bit[prev_mask]];
                    if (!mask_to_allowed[prev_mask] || bcj_x86_test_msbyte(b)) {
                        prev_mask = (prev_mask << 1) | 1U;
                        i++;
                        continue;
                    }
                }
            }
        }

        if (bcj_x86_test_msbyte(buf[i + 4U])) {
            uint32_t src = xz_le32(buf + i + 1U);
            uint32_t dest;
            for (;;) {
                dest = src - (*now_pos + (uint32_t)i + 5U);
                if (prev_mask == 0U) {
                    break;
                }
                {
                    unsigned int shift = (unsigned int)mask_to_bit[prev_mask] * 8U;
                    unsigned char b = (unsigned char)(dest >> (24U - shift));
                    if (!bcj_x86_test_msbyte(b)) {
                        break;
                    }
                    src = dest ^ (((uint32_t)1U << (32U - shift)) - 1U);
                }
            }
            dest &= 0x01FFFFFFUL;
            dest |= ((dest & 0x01000000UL) ? 0xFF000000UL : 0x00000000UL);
            xz_put_le32(buf + i + 1U, dest);
            i += 5U;
            prev_mask = 0U;
        } else {
            prev_mask = (prev_mask << 1) | 1U;
            i++;
        }
    }

    {
        size_t dist = (prev_pos == (size_t)-1) ? (i + 1U) : (i - prev_pos);
        prev_mask = (dist > 3U) ? 0U : ((prev_mask << (dist - 1U)) & 7U);
    }

    *now_pos += (uint32_t)i;
    *prev_mask_p = prev_mask;
    return i;
}

static size_t bcj_arm64_decode(unsigned char *buf, size_t size, uint32_t *now_pos) {
    size_t i;
    size_t limit = size & ~(size_t)3U;

    for (i = 0U; i < limit; i += 4U) {
        uint32_t pc = *now_pos + (uint32_t)i;
        uint32_t instr = xz_le32(buf + i);

        if ((instr >> 26) == 0x25U) {
            /* BL imm26 */
            uint32_t src = instr;
            uint32_t dst = src - (pc >> 2);
            instr = 0x94000000UL | (dst & 0x03FFFFFFUL);
            xz_put_le32(buf + i, instr);
        } else if ((instr & 0x9F000000UL) == 0x90000000UL) {
            /* ADRP */
            uint32_t src = ((instr >> 29) & 3UL) | ((instr >> 3) & 0x001FFFFCUL);
            if (((src + 0x00020000UL) & 0x001C0000UL) == 0UL) {
                uint32_t dst = src - (pc >> 12);
                instr &= 0x9000001FUL;
                instr |= (dst & 3UL) << 29;
                instr |= (dst & 0x0003FFFCUL) << 3;
                instr |= (0UL - (dst & 0x00020000UL)) & 0x00E00000UL;
                xz_put_le32(buf + i, instr);
            }
        }
    }

    *now_pos += (uint32_t)limit;
    return limit;
}

/* --- 3. LZMA Range Decoder & Probability Models --- */

#define LZMA_BIT_MODEL_TOTAL 2048U
#define LZMA_PROB_INIT       1024U
#define LZMA_MOVE_BITS       5U
#define LZMA_TOP_VALUE       0x01000000UL

static void lzma_init_probs(uint16_t *p, size_t count) {
    size_t i;
    for (i = 0U; i < count; i++) {
        p[i] = (uint16_t)LZMA_PROB_INIT;
    }
}

static void lzma_reset_len_dec(utility_lzma_len_dec_t *ld) {
    ld->choice = (uint16_t)LZMA_PROB_INIT;
    ld->choice2 = (uint16_t)LZMA_PROB_INIT;
    lzma_init_probs(&ld->low[0][0], 16U * 8U);
    lzma_init_probs(&ld->mid[0][0], 16U * 8U);
    lzma_init_probs(ld->high, 256U);
}

static void lzma_reset_state(utility_xz_dec_t *s) {
    s->lzma_state = 0U;
    s->rep0 = 0U;
    s->rep1 = 0U;
    s->rep2 = 0U;
    s->rep3 = 0U;
    s->pending_match_len = 0U;
    s->pending_match_dist = 0U;

    lzma_init_probs(&s->is_match[0][0], 12U * 16U);
    lzma_init_probs(s->is_rep, 12U);
    lzma_init_probs(s->is_rep_g0, 12U);
    lzma_init_probs(s->is_rep_g1, 12U);
    lzma_init_probs(s->is_rep_g2, 12U);
    lzma_init_probs(&s->is_rep0_long[0][0], 12U * 16U);
    lzma_init_probs(&s->pos_slot[0][0], 4U * 64U);
    lzma_init_probs(s->pos_special, 115U);
    lzma_init_probs(s->pos_align, 16U);
    lzma_reset_len_dec(&s->len_dec);
    lzma_reset_len_dec(&s->rep_len_dec);
    lzma_init_probs(s->lit_probs, UTILITY_XZ_LIT_PROBS_MAX);
}

static void lzma_reset_dict(utility_xz_dec_t *s) {
    s->dict_pos = 0U;
    s->dict_total = 0;
    s->dict_full = 0;
}

static void rc_normalize(utility_xz_dec_t *s) {
    if (s->rc_range < LZMA_TOP_VALUE) {
        unsigned char b = (s->rc_pos < s->rc_end) ? s->chunk_buf[s->rc_pos++] : 0U;
        s->rc_range <<= 8;
        s->rc_code = (s->rc_code << 8) | (uint32_t)b;
    }
}

static unsigned int rc_bit(utility_xz_dec_t *s, uint16_t *prob) {
    uint32_t bound = (s->rc_range >> 11) * (uint32_t)(*prob);
    if (s->rc_code < bound) {
        s->rc_range = bound;
        *prob = (uint16_t)(*prob + ((LZMA_BIT_MODEL_TOTAL - (unsigned int)(*prob)) >> LZMA_MOVE_BITS));
        rc_normalize(s);
        return 0U;
    } else {
        s->rc_range -= bound;
        s->rc_code -= bound;
        *prob = (uint16_t)(*prob - ((unsigned int)(*prob) >> LZMA_MOVE_BITS));
        rc_normalize(s);
        return 1U;
    }
}

static uint32_t rc_direct_bits(utility_xz_dec_t *s, unsigned int nbits) {
    uint32_t res = 0U;
    while (nbits > 0U) {
        nbits--;
        s->rc_range >>= 1;
        res <<= 1;
        if (s->rc_code >= s->rc_range) {
            s->rc_code -= s->rc_range;
            res |= 1UL;
        }
        rc_normalize(s);
    }
    return res;
}

static unsigned int rc_bittree(utility_xz_dec_t *s, uint16_t *probs, unsigned int nbits) {
    unsigned int m = 1U;
    unsigned int i;
    for (i = 0U; i < nbits; i++) {
        m = (m << 1) | rc_bit(s, &probs[m]);
    }
    return m - (1U << nbits);
}

static unsigned int rc_bittree_rev(utility_xz_dec_t *s, uint16_t *probs, unsigned int nbits) {
    unsigned int m = 1U;
    unsigned int sym = 0U;
    unsigned int i;
    for (i = 0U; i < nbits; i++) {
        unsigned int bit = rc_bit(s, &probs[m]);
        m = (m << 1) | bit;
        sym |= bit << i;
    }
    return sym;
}

static uint32_t lzma_decode_len(utility_xz_dec_t *s, utility_lzma_len_dec_t *ld, unsigned int pos_state) {
    if (rc_bit(s, &ld->choice) == 0U) {
        return (uint32_t)rc_bittree(s, ld->low[pos_state], 3U) + 2UL;
    }
    if (rc_bit(s, &ld->choice2) == 0U) {
        return (uint32_t)rc_bittree(s, ld->mid[pos_state], 3U) + 10UL;
    }
    return (uint32_t)rc_bittree(s, ld->high, 8U) + 18UL;
}

static unsigned char lzma_dict_peek(const utility_xz_dec_t *s, uint32_t dist) {
    uint32_t idx;
    if (dist < s->dict_pos) {
        idx = s->dict_pos - dist - 1U;
    } else {
        idx = s->dict_size + s->dict_pos - dist - 1U;
    }
    return s->dict[idx];
}

static int lzma_dict_valid_dist(const utility_xz_dec_t *s, uint32_t dist) {
    if (dist >= s->dict_size) {
        return 0;
    }
    if (!s->dict_full && (uint64_t)dist >= s->dict_total) {
        return 0;
    }
    return 1;
}

static void lzma_dict_put(utility_xz_dec_t *s, unsigned char b) {
    s->dict[s->dict_pos++] = b;
    if (s->dict_pos >= s->dict_size) {
        s->dict_pos = 0U;
        s->dict_full = 1;
    }
    s->dict_total++;
}

/* --- 4. Output + Block Check + BCJ Filter Emission --- */

static void xz_check_init(utility_xz_dec_t *s) {
    s->chk_crc32 = 0UL;
    s->chk_crc64 = 0;
    utility_sha256_init(&s->chk_sha256);
}

static void xz_check_update(utility_xz_dec_t *s, const unsigned char *data, size_t len) {
    if (len == 0U) {
        return;
    }
    if (s->check_type == 0x01U) {
        s->chk_crc32 = utility_crc32_update(s->chk_crc32, data, len);
    } else if (s->check_type == 0x04U) {
        s->chk_crc64 = utility_crc64_ecma_update(s->chk_crc64, data, len);
    } else if (s->check_type == 0x0AU) {
        utility_sha256_update(&s->chk_sha256, data, len);
    }
}

static int xz_check_verify(utility_xz_dec_t *s) {
    if (s->check_type == 0x00U) {
        return 1;
    }
    if (s->check_type == 0x01U) {
        return (xz_le32(s->chk_buf) == s->chk_crc32) ? 1 : 0;
    }
    if (s->check_type == 0x04U) {
        return (xz_le64(s->chk_buf) == s->chk_crc64) ? 1 : 0;
    }
    if (s->check_type == 0x0AU) {
        unsigned char digest[32];
        utility_sha256_final(&s->chk_sha256, digest);
        return (memcmp(digest, s->chk_buf, 32U) == 0) ? 1 : 0;
    }
    return 0;
}

static size_t xz_bcj_drain_out(
    utility_xz_dec_t *s,
    unsigned char    *out_buf,
    size_t            out_cap,
    size_t           *out_pos,
    int               flush_end
) {
    size_t emitted = 0U;

    if (s->bcj_type == 0U) {
        return 0U;
    }

    for (;;) {
        if (s->bcj_rd == s->bcj_ready) {
            if (s->bcj_ready > 0U) {
                size_t rem = s->bcj_len - s->bcj_ready;
                if (rem > 0U) {
                    memmove(s->bcj_buf, s->bcj_buf + s->bcj_ready, rem);
                }
                s->bcj_len = rem;
                s->bcj_ready = 0U;
                s->bcj_rd = 0U;
            }
            if (s->bcj_len == 0U) {
                break;
            }
            if (!s->bcj_flushed) {
                size_t proc = 0U;
                if (s->bcj_type == 0x04U) {
                    proc = bcj_x86_decode(s->bcj_buf, s->bcj_len, &s->bcj_pos, &s->bcj_x86_mask);
                } else if (s->bcj_type == 0x0AU) {
                    proc = bcj_arm64_decode(s->bcj_buf, s->bcj_len, &s->bcj_pos);
                }
                if (flush_end) {
                    proc = s->bcj_len;
                    s->bcj_flushed = 1;
                }
                s->bcj_ready = proc;
                s->bcj_rd = 0U;
                if (s->bcj_ready == 0U) {
                    break;
                }
            } else {
                break;
            }
        }

        {
            size_t avail = s->bcj_ready - s->bcj_rd;
            size_t room = out_cap - *out_pos;
            size_t take = (avail < room) ? avail : room;
            if (take == 0U) {
                break;
            }
            memcpy(out_buf + *out_pos, s->bcj_buf + s->bcj_rd, take);
            xz_check_update(s, out_buf + *out_pos, take);
            s->blk_uncomp_bytes += (uint64_t)take;
            *out_pos += take;
            s->bcj_rd += take;
            emitted += take;
            if (s->bcj_rd == s->bcj_ready) {
                size_t rem = s->bcj_len - s->bcj_ready;
                if (rem > 0U) {
                    memmove(s->bcj_buf, s->bcj_buf + s->bcj_ready, rem);
                }
                s->bcj_len = rem;
                s->bcj_ready = 0U;
                s->bcj_rd = 0U;
                if (!flush_end) {
                    break;
                }
            }
        }
    }

    return emitted;
}

static int xz_emit_raw_byte(
    utility_xz_dec_t *s,
    unsigned char     b,
    unsigned char    *out_buf,
    size_t            out_cap,
    size_t           *out_pos
) {
    if (s->bcj_type == 0U) {
        if (*out_pos >= out_cap) {
            return 0;
        }
        out_buf[(*out_pos)++] = b;
        xz_check_update(s, &b, 1U);
        s->blk_uncomp_bytes++;
        return 1;
    }

    if (s->bcj_len >= UTILITY_XZ_BCJ_BUF_SIZE) {
        (void)xz_bcj_drain_out(s, out_buf, out_cap, out_pos, 0);
        if (s->bcj_len >= UTILITY_XZ_BCJ_BUF_SIZE) {
            return 0;
        }
    }
    s->bcj_buf[s->bcj_len++] = b;
    if (s->bcj_len >= 256U) {
        (void)xz_bcj_drain_out(s, out_buf, out_cap, out_pos, 0);
    }
    return 1;
}

static int xz_can_emit_byte(const utility_xz_dec_t *s, size_t out_pos, size_t out_cap) {
    if (s->bcj_type == 0U) {
        return (out_pos < out_cap) ? 1 : 0;
    }
    return (s->bcj_len < UTILITY_XZ_BCJ_BUF_SIZE) ? 1 : 0;
}

/* --- 5. Block Header Parser --- */

static utility_xz_status_t xz_parse_block_header(utility_xz_dec_t *s) {
    uint32_t want_crc;
    uint32_t got_crc;
    unsigned char flags;
    unsigned int num_filters;
    unsigned int f;
    size_t pos = 2U;
    int got_lzma2 = 0;

    want_crc = xz_le32(s->bhdr_buf + s->bhdr_size - 4U);
    got_crc = utility_crc32_update(0UL, s->bhdr_buf, s->bhdr_size - 4U);
    if (want_crc != got_crc) {
        return UTILITY_XZ_ERR_CORRUPT;
    }

    flags = s->bhdr_buf[1];
    if ((flags & 0x3CU) != 0U) {
        return UTILITY_XZ_ERR_UNSUPPORTED;
    }
    num_filters = (unsigned int)(flags & 0x03U) + 1U;
    if (num_filters > 2U) {
        return UTILITY_XZ_ERR_UNSUPPORTED;
    }

    s->has_comp_size = (flags & 0x40U) ? 1 : 0;
    s->has_uncomp_size = (flags & 0x80U) ? 1 : 0;
    s->expect_comp_size = 0;
    s->expect_uncomp_size = 0;
    s->bcj_type = 0U;
    s->bcj_pos = 0U;
    s->bcj_x86_mask = 0U;
    s->bcj_len = 0U;
    s->bcj_ready = 0U;
    s->bcj_rd = 0U;
    s->bcj_flushed = 0;

    if (s->has_comp_size) {
        if (xz_decode_vli_buf(s->bhdr_buf, s->bhdr_size - 4U, &pos, &s->expect_comp_size) != 0) {
            return UTILITY_XZ_ERR_CORRUPT;
        }
    }
    if (s->has_uncomp_size) {
        if (xz_decode_vli_buf(s->bhdr_buf, s->bhdr_size - 4U, &pos, &s->expect_uncomp_size) != 0) {
            return UTILITY_XZ_ERR_CORRUPT;
        }
    }

    for (f = 0U; f < num_filters; f++) {
        uint64_t fid = 0;
        uint64_t psize = 0;
        if (xz_decode_vli_buf(s->bhdr_buf, s->bhdr_size - 4U, &pos, &fid) != 0 ||
            xz_decode_vli_buf(s->bhdr_buf, s->bhdr_size - 4U, &pos, &psize) != 0) {
            return UTILITY_XZ_ERR_CORRUPT;
        }
        if (psize > (uint64_t)((s->bhdr_size - 4U) - pos)) {
            return UTILITY_XZ_ERR_CORRUPT;
        }

        if (f + 1U == num_filters) {
            /* Last filter MUST be LZMA2 (0x21) */
            unsigned char dbyte;
            uint32_t dsz;
            if (fid != (uint64_t)0x21U || psize != (uint64_t)1U) {
                return UTILITY_XZ_ERR_UNSUPPORTED;
            }
            dbyte = s->bhdr_buf[pos];
            if (dbyte > 40U) {
                return UTILITY_XZ_ERR_CORRUPT;
            }
            if (dbyte == 40U) {
                return UTILITY_XZ_ERR_UNSUPPORTED;
            }
            dsz = (uint32_t)(2U | (dbyte & 1U)) << ((dbyte >> 1) + 11U);
            if ((uint64_t)dsz > s->max_dict_bytes) {
                return UTILITY_XZ_ERR_UNSUPPORTED;
            }
            if (dsz < 4096U) {
                dsz = 4096U;
            }
            if (dsz > s->dict_alloc) {
                unsigned char *nd = (unsigned char *)malloc(dsz);
                if (!nd) {
                    return UTILITY_XZ_ERR_NOMEM;
                }
                free(s->dict);
                s->dict = nd;
                s->dict_alloc = dsz;
            }
            s->dict_size = dsz;
            got_lzma2 = 1;
        } else {
            /* Preceding BCJ filter: x86 (0x04) or ARM64 (0x0A) */
            if (fid == (uint64_t)0x04U) {
                if (psize == (uint64_t)0U) {
                    s->bcj_pos = 0U;
                } else if (psize == (uint64_t)4U) {
                    s->bcj_pos = xz_le32(s->bhdr_buf + pos);
                } else {
                    return UTILITY_XZ_ERR_CORRUPT;
                }
                s->bcj_type = 0x04U;
            } else if (fid == (uint64_t)0x0AU) {
                if (psize == (uint64_t)0U) {
                    s->bcj_pos = 0U;
                } else if (psize == (uint64_t)4U) {
                    s->bcj_pos = xz_le32(s->bhdr_buf + pos);
                    if ((s->bcj_pos & 3U) != 0U) {
                        return UTILITY_XZ_ERR_CORRUPT;
                    }
                } else {
                    return UTILITY_XZ_ERR_CORRUPT;
                }
                s->bcj_type = 0x0AU;
            } else {
                return UTILITY_XZ_ERR_UNSUPPORTED;
            }
        }
        pos += (size_t)psize;
    }

    if (!got_lzma2) {
        return UTILITY_XZ_ERR_UNSUPPORTED;
    }

    /* All remaining header padding bytes MUST be 0x00 */
    while (pos < s->bhdr_size - 4U) {
        if (s->bhdr_buf[pos++] != 0U) {
            return UTILITY_XZ_ERR_CORRUPT;
        }
    }

    s->blk_comp_bytes = 0;
    s->blk_uncomp_bytes = 0;
    s->lz2_need_dict_reset = 1;
    s->lz2_need_props = 1;
    lzma_reset_dict(s);
    lzma_reset_state(s);
    xz_check_init(s);

    return UTILITY_XZ_OK;
}

/* --- 6. LZMA Compressed Chunk Stepper (Pause/Resume Safe on 1-Byte Out) --- */

static int xz_step_lzma_chunk(
    utility_xz_dec_t *s,
    unsigned char    *out_buf,
    size_t            out_cap,
    size_t           *out_pos
) {
    unsigned int pb_mask = (1U << s->pb) - 1U;
    unsigned int lp_mask = (1U << s->lp) - 1U;

    while (s->lz2_uncomp_rem > 0U) {
        /* Finish any pending match copy first */
        while (s->pending_match_len > 0U) {
            unsigned char b;
            if (!xz_can_emit_byte(s, *out_pos, out_cap)) {
                return 0; /* output full, pause cleanly */
            }
            b = lzma_dict_peek(s, s->pending_match_dist);
            lzma_dict_put(s, b);
            (void)xz_emit_raw_byte(s, b, out_buf, out_cap, out_pos);
            s->pending_match_len--;
            s->lz2_uncomp_rem--;
            if (s->lz2_uncomp_rem == 0U) {
                if (s->pending_match_len > 0U) {
                    return -1; /* match ran past chunk uncompressed size */
                }
                break;
            }
        }

        if (s->lz2_uncomp_rem == 0U) {
            break;
        }

        if (!xz_can_emit_byte(s, *out_pos, out_cap)) {
            return 0;
        }

        {
            unsigned int pos_state = (unsigned int)(s->dict_total & (uint64_t)pb_mask);

            if (rc_bit(s, &s->is_match[s->lzma_state][pos_state]) == 0U) {
                /* Literal byte */
                unsigned char prev_b = (s->dict_total > 0) ? lzma_dict_peek(s, 0U) : 0U;
                unsigned int sub_idx = ((((unsigned int)(s->dict_total & (uint64_t)lp_mask)) << s->lc) +
                                        ((unsigned int)prev_b >> (8U - s->lc))) * 0x300U;
                uint16_t *probs = s->lit_probs + sub_idx;
                unsigned int sym = 1U;

                if (s->lzma_state >= 7U) {
                    unsigned int match_b = (unsigned int)lzma_dict_peek(s, s->rep0);
                    do {
                        unsigned int match_bit = (match_b >> 7) & 1U;
                        unsigned int bit;
                        match_b <<= 1;
                        bit = rc_bit(s, &probs[((1U + match_bit) << 8) + sym]);
                        sym = (sym << 1) | bit;
                        if (match_bit != bit) {
                            break;
                        }
                    } while (sym < 0x100U);
                }
                while (sym < 0x100U) {
                    sym = (sym << 1) | rc_bit(s, &probs[sym]);
                }

                lzma_dict_put(s, (unsigned char)sym);
                (void)xz_emit_raw_byte(s, (unsigned char)sym, out_buf, out_cap, out_pos);
                s->lz2_uncomp_rem--;

                if (s->lzma_state < 4U) {
                    s->lzma_state = 0U;
                } else if (s->lzma_state < 10U) {
                    s->lzma_state -= 3U;
                } else {
                    s->lzma_state -= 6U;
                }
            } else {
                /* Match or RepMatch */
                uint32_t len;
                if (rc_bit(s, &s->is_rep[s->lzma_state]) == 1U) {
                    if (rc_bit(s, &s->is_rep_g0[s->lzma_state]) == 0U) {
                        if (rc_bit(s, &s->is_rep0_long[s->lzma_state][pos_state]) == 0U) {
                            /* ShortRep (1 byte at rep0) */
                            unsigned char b;
                            if (!lzma_dict_valid_dist(s, s->rep0)) {
                                return -1;
                            }
                            b = lzma_dict_peek(s, s->rep0);
                            lzma_dict_put(s, b);
                            (void)xz_emit_raw_byte(s, b, out_buf, out_cap, out_pos);
                            s->lz2_uncomp_rem--;
                            s->lzma_state = (s->lzma_state < 7U) ? 9U : 11U;
                            continue;
                        }
                    } else {
                        uint32_t dist;
                        if (rc_bit(s, &s->is_rep_g1[s->lzma_state]) == 0U) {
                            dist = s->rep1;
                        } else {
                            if (rc_bit(s, &s->is_rep_g2[s->lzma_state]) == 0U) {
                                dist = s->rep2;
                            } else {
                                dist = s->rep3;
                                s->rep3 = s->rep2;
                            }
                            s->rep2 = s->rep1;
                        }
                        s->rep1 = s->rep0;
                        s->rep0 = dist;
                    }
                    len = lzma_decode_len(s, &s->rep_len_dec, pos_state);
                    s->lzma_state = (s->lzma_state < 7U) ? 8U : 11U;
                } else {
                    /* Simple Match */
                    unsigned int len_state;
                    unsigned int slot;
                    uint32_t dist;

                    s->rep3 = s->rep2;
                    s->rep2 = s->rep1;
                    s->rep1 = s->rep0;
                    len = lzma_decode_len(s, &s->len_dec, pos_state);
                    s->lzma_state = (s->lzma_state < 7U) ? 7U : 10U;

                    len_state = (len - 2U < 4U) ? (unsigned int)(len - 2U) : 3U;
                    slot = rc_bittree(s, s->pos_slot[len_state], 6U);
                    if (slot < 4U) {
                        dist = (uint32_t)slot;
                    } else {
                        unsigned int direct_bits = (slot >> 1) - 1U;
                        dist = (uint32_t)(2U | (slot & 1U)) << direct_bits;
                        if (slot < 14U) {
                            dist += (uint32_t)rc_bittree_rev(
                                s, s->pos_special + (dist - slot), direct_bits);
                        } else {
                            dist += rc_direct_bits(s, direct_bits - 4U) << 4;
                            dist += (uint32_t)rc_bittree_rev(s, s->pos_align, 4U);
                        }
                    }
                    s->rep0 = dist;
                }

                if (!lzma_dict_valid_dist(s, s->rep0) || len > s->lz2_uncomp_rem) {
                    return -1;
                }
                s->pending_match_len = len;
                s->pending_match_dist = s->rep0;
            }
        }
    }

    /* Verify range coder finished cleanly at end of chunk */
    if (s->rc_code != 0UL || s->rc_pos != s->rc_end) {
        return -1;
    }
    return 1;
}

/* --- 7. Streaming XZ Container State Machine --- */

enum {
    XZ_ST_STREAM_HDR = 0,
    XZ_ST_BLK_OR_IDX,
    XZ_ST_BLK_HDR,
    XZ_ST_LZ2_CTRL,
    XZ_ST_LZ2_HDR,
    XZ_ST_LZ2_UNCOMP,
    XZ_ST_LZ2_FILL_COMP,
    XZ_ST_LZ2_RUN_LZMA,
    XZ_ST_BCJ_FLUSH,
    XZ_ST_BLK_PAD,
    XZ_ST_BLK_CHECK,
    XZ_ST_IDX_COUNT,
    XZ_ST_IDX_UNPADDED,
    XZ_ST_IDX_UNCOMP,
    XZ_ST_IDX_PAD,
    XZ_ST_IDX_CRC,
    XZ_ST_FOOTER,
    XZ_ST_STREAM_PAD,
    XZ_ST_DONE,
    XZ_ST_ERROR
};

static void xz_reset_stream(utility_xz_dec_t *s) {
    s->state = XZ_ST_STREAM_HDR;
    s->hdr_pos = 0U;
    s->blocks_seen = 0;
    s->stream_pad_count = 0U;
    utility_sha256_init(&s->blk_index_hash);
    utility_sha256_init(&s->idx_index_hash);
}

void utility_xz_dec_init(utility_xz_dec_t *s, uint64_t max_dict_bytes) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->max_dict_bytes = (max_dict_bytes == 0 || max_dict_bytes > UTILITY_XZ_MAX_DICT_SIZE)
                        ? UTILITY_XZ_MAX_DICT_SIZE : max_dict_bytes;
    crc64_init_table();
    xz_reset_stream(s);
}

void utility_xz_dec_destroy(utility_xz_dec_t *s) {
    if (!s) {
        return;
    }
    if (s->dict) {
        free(s->dict);
        s->dict = NULL;
    }
    s->dict_alloc = 0U;
    s->dict_size = 0U;
}

static int xz_vli_feed_byte(utility_xz_dec_t *s, unsigned char b, uint64_t *out) {
    s->idx_crc32 = utility_crc32_update(s->idx_crc32, &b, 1U);
    s->idx_bytes++;
    if (s->vli_bytes >= 9U) {
        return -1;
    }
    s->vli_val |= ((uint64_t)(b & 0x7FU)) << s->vli_shift;
    s->vli_shift += 7U;
    s->vli_bytes++;
    if ((b & 0x80U) == 0U) {
        *out = s->vli_val;
        s->vli_val = 0;
        s->vli_shift = 0U;
        s->vli_bytes = 0U;
        return 1;
    }
    return 0;
}

utility_xz_status_t utility_xz_dec_step(
    utility_xz_dec_t    *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
) {
    static const unsigned char k_xz_magic[6] = { 0xFDU, 0x37U, 0x7AU, 0x58U, 0x5AU, 0x00U };
    size_t in_pos = 0U;
    size_t out_pos = 0U;
    utility_xz_status_t rc = UTILITY_XZ_OK;

    if (in_consumed) *in_consumed = 0U;
    if (out_produced) *out_produced = 0U;
    if (!s || (!in_buf && in_len > 0U) || (!out_buf && out_cap > 0U)) {
        return UTILITY_XZ_ERR_INVAL;
    }

    for (;;) {
        switch (s->state) {
            case XZ_ST_STREAM_HDR:
                while (s->hdr_pos < 12U && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < 12U) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                if (memcmp(s->hdr_buf, k_xz_magic, 6U) != 0) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (s->hdr_buf[6] != 0x00U || (s->hdr_buf[7] & 0xF0U) != 0U) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_UNSUPPORTED;
                    goto done;
                }
                if (xz_le32(s->hdr_buf + 8) != utility_crc32_update(0UL, s->hdr_buf + 6, 2U)) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                s->stream_flags[0] = s->hdr_buf[6];
                s->stream_flags[1] = s->hdr_buf[7];
                s->check_type = (unsigned int)(s->hdr_buf[7] & 0x0FU);
                if (s->check_type == 0x00U) {
                    s->check_size = 0U;
                } else if (s->check_type == 0x01U) {
                    s->check_size = 4U;
                } else if (s->check_type == 0x04U) {
                    s->check_size = 8U;
                } else if (s->check_type == 0x0AU) {
                    s->check_size = 32U;
                } else {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_UNSUPPORTED;
                    goto done;
                }
                s->state = XZ_ST_BLK_OR_IDX;
                break;

            case XZ_ST_BLK_OR_IDX: {
                unsigned char b;
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                b = in_buf[in_pos++];
                if (b == 0x00U) {
                    /* Begin Index */
                    s->idx_crc32 = utility_crc32_update(0UL, &b, 1U);
                    s->idx_bytes = 1;
                    s->vli_val = 0;
                    s->vli_shift = 0U;
                    s->vli_bytes = 0U;
                    s->idx_records_seen = 0;
                    s->state = XZ_ST_IDX_COUNT;
                } else {
                    s->bhdr_size = ((unsigned int)b + 1U) * 4U;
                    s->bhdr_buf[0] = b;
                    s->bhdr_pos = 1U;
                    s->state = XZ_ST_BLK_HDR;
                }
                break;
            }

            case XZ_ST_BLK_HDR: {
                utility_xz_status_t bst;
                while (s->bhdr_pos < s->bhdr_size && in_pos < in_len) {
                    s->bhdr_buf[s->bhdr_pos++] = in_buf[in_pos++];
                }
                if (s->bhdr_pos < s->bhdr_size) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                bst = xz_parse_block_header(s);
                if (bst != UTILITY_XZ_OK) {
                    s->state = XZ_ST_ERROR;
                    rc = bst;
                    goto done;
                }
                s->state = XZ_ST_LZ2_CTRL;
                break;
            }

            case XZ_ST_LZ2_CTRL: {
                unsigned char c;
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                c = in_buf[in_pos++];
                s->blk_comp_bytes++;
                s->lz2_ctrl = c;

                if (c == 0x00U) {
                    /* End of LZMA2 stream */
                    s->state = XZ_ST_BCJ_FLUSH;
                } else if (c == 0x01U || c == 0x02U) {
                    if (c == 0x01U) {
                        lzma_reset_dict(s);
                        s->lz2_need_dict_reset = 0;
                    } else if (s->lz2_need_dict_reset) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    s->lz2_hdr_need = 2U;
                    s->lz2_hdr_pos = 0U;
                    s->state = XZ_ST_LZ2_HDR;
                } else if (c >= 0x80U) {
                    unsigned int reset_mode = (unsigned int)((c >> 5) & 3U);
                    if (reset_mode == 3U) {
                        lzma_reset_dict(s);
                        s->lz2_need_dict_reset = 0;
                    } else if (s->lz2_need_dict_reset) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    if (reset_mode >= 1U) {
                        lzma_reset_state(s);
                    }
                    if (reset_mode < 2U && s->lz2_need_props) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    s->lz2_hdr_need = (reset_mode >= 2U) ? 5U : 4U;
                    s->lz2_hdr_pos = 0U;
                    s->state = XZ_ST_LZ2_HDR;
                } else {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                break;
            }

            case XZ_ST_LZ2_HDR:
                while (s->lz2_hdr_pos < s->lz2_hdr_need && in_pos < in_len) {
                    s->lz2_hdr[s->lz2_hdr_pos++] = in_buf[in_pos++];
                    s->blk_comp_bytes++;
                }
                if (s->lz2_hdr_pos < s->lz2_hdr_need) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                if (s->lz2_ctrl == 0x01U || s->lz2_ctrl == 0x02U) {
                    s->lz2_uncomp_rem = (((uint32_t)s->lz2_hdr[0] << 8) | (uint32_t)s->lz2_hdr[1]) + 1UL;
                    s->state = XZ_ST_LZ2_UNCOMP;
                } else {
                    s->lz2_uncomp_rem = ((((uint32_t)(s->lz2_ctrl & 0x1FU)) << 16) |
                                         ((uint32_t)s->lz2_hdr[0] << 8) |
                                         (uint32_t)s->lz2_hdr[1]) + 1UL;
                    s->lz2_comp_size = (((uint32_t)s->lz2_hdr[2] << 8) | (uint32_t)s->lz2_hdr[3]) + 1UL;
                    if (s->lz2_comp_size < 5U || s->lz2_comp_size > UTILITY_XZ_CHUNK_BUF_SIZE) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    if (s->lz2_hdr_need == 5U) {
                        unsigned int prop = (unsigned int)s->lz2_hdr[4];
                        if (prop >= 225U) {
                            s->state = XZ_ST_ERROR;
                            rc = UTILITY_XZ_ERR_CORRUPT;
                            goto done;
                        }
                        s->pb = prop / 45U;
                        prop -= s->pb * 45U;
                        s->lp = prop / 9U;
                        s->lc = prop - s->lp * 9U;
                        if (s->lc + s->lp > 4U) {
                            s->state = XZ_ST_ERROR;
                            rc = UTILITY_XZ_ERR_CORRUPT;
                            goto done;
                        }
                        s->lz2_need_props = 0;
                    }
                    s->lz2_comp_pos = 0U;
                    s->state = XZ_ST_LZ2_FILL_COMP;
                }
                break;

            case XZ_ST_LZ2_UNCOMP:
                while (s->lz2_uncomp_rem > 0U) {
                    unsigned char b;
                    if (!xz_can_emit_byte(s, out_pos, out_cap)) {
                        if (s->bcj_type != 0U) {
                            (void)xz_bcj_drain_out(s, out_buf, out_cap, &out_pos, 0);
                        }
                        if (!xz_can_emit_byte(s, out_pos, out_cap)) {
                            rc = UTILITY_XZ_OUT_FULL;
                            goto done;
                        }
                    }
                    if (in_pos >= in_len) {
                        rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                        goto done;
                    }
                    b = in_buf[in_pos++];
                    s->blk_comp_bytes++;
                    lzma_dict_put(s, b);
                    (void)xz_emit_raw_byte(s, b, out_buf, out_cap, &out_pos);
                    s->lz2_uncomp_rem--;
                }
                s->state = XZ_ST_LZ2_CTRL;
                break;

            case XZ_ST_LZ2_FILL_COMP:
                while (s->lz2_comp_pos < s->lz2_comp_size && in_pos < in_len) {
                    size_t avail = in_len - in_pos;
                    size_t need = (size_t)(s->lz2_comp_size - s->lz2_comp_pos);
                    size_t take = (avail < need) ? avail : need;
                    memcpy(s->chunk_buf + s->lz2_comp_pos, in_buf + in_pos, take);
                    s->lz2_comp_pos += (uint32_t)take;
                    in_pos += take;
                    s->blk_comp_bytes += (uint64_t)take;
                }
                if (s->lz2_comp_pos < s->lz2_comp_size) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                if (s->chunk_buf[0] != 0x00U) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                s->rc_range = 0xFFFFFFFFUL;
                s->rc_code = ((uint32_t)s->chunk_buf[1] << 24) |
                             ((uint32_t)s->chunk_buf[2] << 16) |
                             ((uint32_t)s->chunk_buf[3] << 8) |
                             ((uint32_t)s->chunk_buf[4]);
                s->rc_pos = 5U;
                s->rc_end = (size_t)s->lz2_comp_size;
                s->state = XZ_ST_LZ2_RUN_LZMA;
                break;

            case XZ_ST_LZ2_RUN_LZMA: {
                int lrc = xz_step_lzma_chunk(s, out_buf, out_cap, &out_pos);
                if (lrc < 0) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (lrc == 0) {
                    if (s->bcj_type != 0U) {
                        (void)xz_bcj_drain_out(s, out_buf, out_cap, &out_pos, 0);
                        if (xz_can_emit_byte(s, out_pos, out_cap)) {
                            continue;
                        }
                    }
                    rc = UTILITY_XZ_OUT_FULL;
                    goto done;
                }
                s->state = XZ_ST_LZ2_CTRL;
                break;
            }

            case XZ_ST_BCJ_FLUSH:
                if (s->bcj_type != 0U && s->bcj_len > 0U) {
                    (void)xz_bcj_drain_out(s, out_buf, out_cap, &out_pos, 1);
                    if (s->bcj_len > 0U) {
                        rc = UTILITY_XZ_OUT_FULL;
                        goto done;
                    }
                }
                if (s->has_comp_size && s->blk_comp_bytes != s->expect_comp_size) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (s->has_uncomp_size && s->blk_uncomp_bytes != s->expect_uncomp_size) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                s->pad_rem = (unsigned int)((4U - (unsigned int)(s->blk_comp_bytes & 3U)) & 3U);
                s->state = XZ_ST_BLK_PAD;
                break;

            case XZ_ST_BLK_PAD:
                while (s->pad_rem > 0U) {
                    if (in_pos >= in_len) {
                        rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                        goto done;
                    }
                    if (in_buf[in_pos++] != 0x00U) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    s->pad_rem--;
                }
                s->chk_pos = 0U;
                s->state = XZ_ST_BLK_CHECK;
                break;

            case XZ_ST_BLK_CHECK:
                while (s->chk_pos < s->check_size && in_pos < in_len) {
                    s->chk_buf[s->chk_pos++] = in_buf[in_pos++];
                }
                if (s->chk_pos < s->check_size) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                if (!xz_check_verify(s)) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CHECKSUM;
                    goto done;
                }
                {
                    /* Hash (unpadded_size, uncompressed_size) into constant-memory Index verifier */
                    unsigned char rec[16];
                    uint64_t unpadded = (uint64_t)s->bhdr_size + s->blk_comp_bytes + (uint64_t)s->check_size;
                    xz_put_le64(rec, unpadded);
                    xz_put_le64(rec + 8, s->blk_uncomp_bytes);
                    utility_sha256_update(&s->blk_index_hash, rec, 16U);
                    s->blocks_seen++;
                }
                s->state = XZ_ST_BLK_OR_IDX;
                break;

            case XZ_ST_IDX_COUNT: {
                int vrc;
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                vrc = xz_vli_feed_byte(s, in_buf[in_pos++], &s->idx_records_expect);
                if (vrc < 0) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (vrc == 1) {
                    if (s->idx_records_expect != s->blocks_seen) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    if (s->idx_records_expect == 0) {
                        s->pad_rem = (unsigned int)((4U - (unsigned int)(s->idx_bytes & 3U)) & 3U);
                        s->state = XZ_ST_IDX_PAD;
                    } else {
                        s->state = XZ_ST_IDX_UNPADDED;
                    }
                }
                break;
            }

            case XZ_ST_IDX_UNPADDED: {
                int vrc;
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                vrc = xz_vli_feed_byte(s, in_buf[in_pos++], &s->idx_cur_unpadded);
                if (vrc < 0) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (vrc == 1) {
                    s->state = XZ_ST_IDX_UNCOMP;
                }
                break;
            }

            case XZ_ST_IDX_UNCOMP: {
                int vrc;
                if (in_pos >= in_len) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                vrc = xz_vli_feed_byte(s, in_buf[in_pos++], &s->idx_cur_uncomp);
                if (vrc < 0) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (vrc == 1) {
                    unsigned char rec[16];
                    xz_put_le64(rec, s->idx_cur_unpadded);
                    xz_put_le64(rec + 8, s->idx_cur_uncomp);
                    utility_sha256_update(&s->idx_index_hash, rec, 16U);
                    s->idx_records_seen++;
                    if (s->idx_records_seen < s->idx_records_expect) {
                        s->state = XZ_ST_IDX_UNPADDED;
                    } else {
                        s->pad_rem = (unsigned int)((4U - (unsigned int)(s->idx_bytes & 3U)) & 3U);
                        s->state = XZ_ST_IDX_PAD;
                    }
                }
                break;
            }

            case XZ_ST_IDX_PAD:
                while (s->pad_rem > 0U) {
                    unsigned char b;
                    if (in_pos >= in_len) {
                        rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                        goto done;
                    }
                    b = in_buf[in_pos++];
                    if (b != 0x00U) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                    s->idx_crc32 = utility_crc32_update(s->idx_crc32, &b, 1U);
                    s->idx_bytes++;
                    s->pad_rem--;
                }
                s->chk_pos = 0U;
                s->state = XZ_ST_IDX_CRC;
                break;

            case XZ_ST_IDX_CRC:
                while (s->chk_pos < 4U && in_pos < in_len) {
                    s->chk_buf[s->chk_pos++] = in_buf[in_pos++];
                }
                if (s->chk_pos < 4U) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                s->idx_bytes += 4;
                if (xz_le32(s->chk_buf) != s->idx_crc32) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CHECKSUM;
                    goto done;
                }
                {
                    unsigned char d1[32];
                    unsigned char d2[32];
                    utility_sha256_final(&s->blk_index_hash, d1);
                    utility_sha256_final(&s->idx_index_hash, d2);
                    if (memcmp(d1, d2, 32U) != 0) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                }
                s->hdr_pos = 0U;
                s->state = XZ_ST_FOOTER;
                break;

            case XZ_ST_FOOTER:
                while (s->hdr_pos < 12U && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < 12U) {
                    rc = finish ? UTILITY_XZ_ERR_TRUNCATED : UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                if (s->hdr_buf[10] != 0x59U || s->hdr_buf[11] != 0x5AU) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                if (xz_le32(s->hdr_buf) != utility_crc32_update(0UL, s->hdr_buf + 4, 6U)) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CHECKSUM;
                    goto done;
                }
                if (s->hdr_buf[8] != s->stream_flags[0] || s->hdr_buf[9] != s->stream_flags[1]) {
                    s->state = XZ_ST_ERROR;
                    rc = UTILITY_XZ_ERR_CORRUPT;
                    goto done;
                }
                {
                    uint64_t bwd = ((uint64_t)xz_le32(s->hdr_buf + 4) + 1U) * 4U;
                    if (bwd != s->idx_bytes) {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                }
                s->stream_pad_count = 0U;
                s->state = XZ_ST_STREAM_PAD;
                break;

            case XZ_ST_STREAM_PAD:
                while (in_pos < in_len) {
                    if (in_buf[in_pos] == 0x00U) {
                        in_pos++;
                        s->stream_pad_count++;
                    } else if (in_buf[in_pos] == 0xFDU) {
                        if ((s->stream_pad_count & 3U) != 0U) {
                            s->state = XZ_ST_ERROR;
                            rc = UTILITY_XZ_ERR_CORRUPT;
                            goto done;
                        }
                        xz_reset_stream(s);
                        break;
                    } else {
                        s->state = XZ_ST_ERROR;
                        rc = UTILITY_XZ_ERR_CORRUPT;
                        goto done;
                    }
                }
                if (s->state == XZ_ST_STREAM_PAD) {
                    if (finish) {
                        if ((s->stream_pad_count & 3U) != 0U) {
                            s->state = XZ_ST_ERROR;
                            rc = UTILITY_XZ_ERR_CORRUPT;
                            goto done;
                        }
                        s->state = XZ_ST_DONE;
                        rc = UTILITY_XZ_STREAM_END;
                        goto done;
                    }
                    rc = UTILITY_XZ_NEED_INPUT;
                    goto done;
                }
                break;

            case XZ_ST_DONE:
                rc = UTILITY_XZ_STREAM_END;
                goto done;

            default:
                rc = UTILITY_XZ_ERR_CORRUPT;
                goto done;
        }
    }

done:
    if (in_consumed) *in_consumed = in_pos;
    if (out_produced) *out_produced = out_pos;
    return rc;
}

/* --- 8. Spec-Valid Streaming XZ Container Packer (LZMA2 Uncompressed + CRC64) --- */

enum {
    XZ_ENC_INIT = 0,
    XZ_ENC_RUN,
    XZ_ENC_DONE
};

static void xz_enc_push(utility_xz_enc_t *s, const unsigned char *data, size_t len) {
    if (s->out_wr + len <= sizeof(s->out_buf)) {
        memcpy(s->out_buf + s->out_wr, data, len);
        s->out_wr += len;
    }
}

static void xz_enc_emit_stream_and_block_hdr(utility_xz_enc_t *s) {
    unsigned char shdr[12];
    unsigned char bhdr[12];
    uint32_t crc;

    /* Stream Header: magic + flags (CRC64 = 0x04) + CRC32 */
    shdr[0] = 0xFDU; shdr[1] = 0x37U; shdr[2] = 0x7AU;
    shdr[3] = 0x58U; shdr[4] = 0x5AU; shdr[5] = 0x00U;
    shdr[6] = 0x00U; shdr[7] = 0x04U;
    crc = utility_crc32_update(0UL, shdr + 6, 2U);
    xz_put_le32(shdr + 8, crc);
    xz_enc_push(s, shdr, 12U);

    /* Block Header (12 bytes): size=(2+1)*4=12, 1 filter=LZMA2 (0x21, props=1, dict=4KB=0x00) */
    memset(bhdr, 0, sizeof(bhdr));
    bhdr[0] = 0x02U;
    bhdr[1] = 0x00U; /* 1 filter, no optional sizes */
    bhdr[2] = 0x21U; /* LZMA2 */
    bhdr[3] = 0x01U; /* props len 1 */
    bhdr[4] = 0x00U; /* dict size = 4096 bytes */
    crc = utility_crc32_update(0UL, bhdr, 8U);
    xz_put_le32(bhdr + 8, crc);
    xz_enc_push(s, bhdr, 12U);
}

static void xz_enc_flush_chunk(utility_xz_enc_t *s) {
    unsigned char chdr[3];
    size_t len = s->in_len;
    if (len == 0U) {
        return;
    }
    chdr[0] = s->first_chunk ? 0x01U : 0x02U;
    chdr[1] = (unsigned char)(((len - 1U) >> 8) & 0xFFU);
    chdr[2] = (unsigned char)((len - 1U) & 0xFFU);
    s->first_chunk = 0;

    xz_enc_push(s, chdr, 3U);
    xz_enc_push(s, s->in_buf, len);
    s->comp_bytes += (uint64_t)(3U + len);
    s->uncomp_bytes += (uint64_t)len;
    s->crc64 = utility_crc64_ecma_update(s->crc64, s->in_buf, len);
    s->in_len = 0U;
}

static void xz_enc_emit_finish(utility_xz_enc_t *s) {
    unsigned char zero = 0x00U;
    unsigned int pad;
    unsigned char chk[8];
    unsigned char idx[64];
    size_t ipos = 0U;
    uint64_t unpadded;
    uint32_t icrc;
    unsigned char ftr[12];
    uint32_t bwd;

    /* LZMA2 end-of-payload marker */
    xz_enc_push(s, &zero, 1U);
    s->comp_bytes += 1;

    /* Block padding to 4-byte multiple */
    pad = (unsigned int)((4U - (unsigned int)(s->comp_bytes & 3U)) & 3U);
    while (pad > 0U) {
        xz_enc_push(s, &zero, 1U);
        pad--;
    }

    /* Block CRC64-ECMA check */
    xz_put_le64(chk, s->crc64);
    xz_enc_push(s, chk, 8U);

    /* Index: 0x00 + num_records(1) + unpadded + uncomp + pad + CRC32 */
    unpadded = (uint64_t)12U + s->comp_bytes + (uint64_t)8U;
    idx[ipos++] = 0x00U;
    ipos += xz_encode_vli(idx + ipos, 1);
    ipos += xz_encode_vli(idx + ipos, unpadded);
    ipos += xz_encode_vli(idx + ipos, s->uncomp_bytes);
    while ((ipos & 3U) != 0U) {
        idx[ipos++] = 0x00U;
    }
    icrc = utility_crc32_update(0UL, idx, ipos);
    xz_put_le32(idx + ipos, icrc);
    ipos += 4U;
    xz_enc_push(s, idx, ipos);

    /* Stream Footer (12 bytes) */
    bwd = (uint32_t)((ipos / 4U) - 1U);
    xz_put_le32(ftr + 4, bwd);
    ftr[8] = 0x00U;
    ftr[9] = 0x04U;
    icrc = utility_crc32_update(0UL, ftr + 4, 6U);
    xz_put_le32(ftr, icrc);
    ftr[10] = 0x59U;
    ftr[11] = 0x5AU;
    xz_enc_push(s, ftr, 12U);
}

void utility_xz_enc_init(utility_xz_enc_t *s) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->state = XZ_ENC_INIT;
    s->first_chunk = 1;
    crc64_init_table();
}

utility_xz_status_t utility_xz_enc_step(
    utility_xz_enc_t    *s,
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
        return UTILITY_XZ_ERR_INVAL;
    }

    if (s->state == XZ_ENC_INIT) {
        xz_enc_emit_stream_and_block_hdr(s);
        s->state = XZ_ENC_RUN;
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
                return UTILITY_XZ_OUT_FULL;
            }
        }

        if (s->state == XZ_ENC_DONE) {
            if (in_consumed) *in_consumed = in_pos;
            if (out_produced) *out_produced = out_pos;
            return UTILITY_XZ_STREAM_END;
        }

        if (in_pos < in_len && s->in_len < UTILITY_XZ_CHUNK_BUF_SIZE) {
            size_t room = UTILITY_XZ_CHUNK_BUF_SIZE - s->in_len;
            size_t avail = in_len - in_pos;
            size_t take = (avail < room) ? avail : room;
            memcpy(s->in_buf + s->in_len, in_buf + in_pos, take);
            s->in_len += take;
            in_pos += take;
        }

        if (s->in_len == UTILITY_XZ_CHUNK_BUF_SIZE) {
            xz_enc_flush_chunk(s);
            continue;
        }

        if (finish && in_pos == in_len) {
            xz_enc_flush_chunk(s);
            xz_enc_emit_finish(s);
            s->state = XZ_ENC_DONE;
            continue;
        }

        if (in_consumed) *in_consumed = in_pos;
        if (out_produced) *out_produced = out_pos;
        return UTILITY_XZ_NEED_INPUT;
    }
}
