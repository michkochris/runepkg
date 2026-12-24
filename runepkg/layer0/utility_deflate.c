/******************************************************************************
- Filename:    utility_deflate.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming GZIP / DEFLATE (RFC 1951 &
               RFC 1952) inflate and deflate implementation.
               - Constant-memory 32 KB sliding window
               - 1-byte input split & 1-byte output buffer pause/resume safe
               - Stored (BTYPE=00), Fixed Huffman (BTYPE=01), Dynamic Huffman (BTYPE=10)
               - Multi-member GZIP + full FEXTRA/FNAME/FCOMMENT/FHCRC + CRC32/ISIZE
               - Streaming LZ77 hash-chain + Fixed/Stored block encoder
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_deflate.h"
#include <string.h>

/* --- 1. IEEE 802.3 CRC-32 (lazy-initialized pure C89 table) --- */

static uint32_t g_crc32_table[256];
static int      g_crc32_ready = 0;

static void crc32_init_table(void) {
    unsigned int i;
    int b;
    if (g_crc32_ready) {
        return;
    }
    for (i = 0U; i < 256U; i++) {
        uint32_t c = (uint32_t)i;
        for (b = 0; b < 8; b++) {
            if (c & 1UL) {
                c = (c >> 1) ^ 0xEDB88320UL;
            } else {
                c >>= 1;
            }
        }
        g_crc32_table[i] = c;
    }
    g_crc32_ready = 1;
}

uint32_t utility_crc32_update(uint32_t crc, const unsigned char *data, size_t len) {
    size_t i;
    uint32_t c;

    if (!g_crc32_ready) {
        crc32_init_table();
    }
    if (!data || len == 0U) {
        return crc;
    }
    c = ~crc;
    for (i = 0U; i < len; i++) {
        c = g_crc32_table[(c ^ (uint32_t)data[i]) & 0xFFU] ^ (c >> 8);
    }
    return ~c;
}

/* --- 2. RFC 1951 Constant Tables --- */

static const unsigned char k_cl_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

static const unsigned short k_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13,
    15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
    67, 83, 99, 115, 131, 163, 195, 227, 258
};

static const unsigned char k_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
    1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 4, 4, 5, 5, 5, 5, 0
};

static const unsigned short k_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25,
    33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};

static const unsigned char k_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3,
    4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static uint32_t read_le32(const unsigned char p[4]) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* --- 3. Canonical Huffman Tree Construction & Bit-by-Bit Decoder --- */

static int huff_build(
    utility_huff_table_t *tab,
    const unsigned char  *lens,
    unsigned int          num_syms,
    int                   allow_empty
) {
    unsigned short offs[UTILITY_DEFLATE_MAX_BITS + 1U];
    unsigned int i;
    unsigned int bits;
    unsigned int code;
    unsigned int sym_idx;
    int left;

    memset(tab, 0, sizeof(*tab));
    tab->num_syms = num_syms;

    for (i = 0U; i < num_syms; i++) {
        if (lens[i] > UTILITY_DEFLATE_MAX_BITS) {
            return -1;
        }
        if (lens[i] > 0U) {
            tab->count[lens[i]]++;
            if (lens[i] > tab->max_bits) {
                tab->max_bits = lens[i];
            }
        }
    }

    if (tab->max_bits == 0U) {
        return allow_empty ? 0 : -1;
    }

    /* Validate Kraft inequality: reject oversubscribed codes */
    left = 1;
    for (bits = 1U; bits <= tab->max_bits; bits++) {
        left <<= 1;
        left -= (int)tab->count[bits];
        if (left < 0) {
            return -1;
        }
    }

    /* Incomplete trees are only permitted when single-symbol (left == 1 at 1 bit) or allow_empty */
    if (left > 0 && !allow_empty) {
        /* RFC 1951 permits incomplete trees for distance tables or 1-symbol tables */
        unsigned int non_zero = 0U;
        for (bits = 1U; bits <= tab->max_bits; bits++) {
            non_zero += tab->count[bits];
        }
        if (non_zero > 1U) {
            return -1;
        }
    }

    code = 0U;
    sym_idx = 0U;
    for (bits = 1U; bits <= UTILITY_DEFLATE_MAX_BITS; bits++) {
        tab->first_code[bits] = (unsigned short)code;
        tab->first_sym[bits] = (unsigned short)sym_idx;
        offs[bits] = (unsigned short)sym_idx;
        code = (code + tab->count[bits]) << 1;
        sym_idx += tab->count[bits];
    }

    for (i = 0U; i < num_syms; i++) {
        if (lens[i] > 0U) {
            tab->symbols[offs[lens[i]]++] = (unsigned short)i;
        }
    }

    return 0;
}

static void huff_build_fixed(utility_huff_table_t *lit_tab, utility_huff_table_t *dist_tab) {
    unsigned char lit_lens[288];
    unsigned char dist_lens[32];
    unsigned int i;

    for (i = 0U; i <= 143U; i++) lit_lens[i] = 8U;
    for (i = 144U; i <= 255U; i++) lit_lens[i] = 9U;
    for (i = 256U; i <= 279U; i++) lit_lens[i] = 7U;
    for (i = 280U; i <= 287U; i++) lit_lens[i] = 8U;
    for (i = 0U; i < 32U; i++) dist_lens[i] = 5U;

    (void)huff_build(lit_tab, lit_lens, 288U, 0);
    (void)huff_build(dist_tab, dist_lens, 32U, 1);
}

/* --- 4. Streaming Inflate State Machine --- */

enum {
    INF_GZ_HDR = 0,
    INF_GZ_XLEN,
    INF_GZ_EXTRA,
    INF_GZ_FNAME,
    INF_GZ_FCOMMENT,
    INF_GZ_FHCRC,
    INF_BLK_HDR,
    INF_STORED_LEN,
    INF_STORED_DATA,
    INF_DYN_HDR,
    INF_DYN_CL_LENS,
    INF_DYN_CODES,
    INF_DYN_CODES_REP,
    INF_HUFF_LIT,
    INF_HUFF_LEN_EXTRA,
    INF_HUFF_DIST,
    INF_HUFF_DIST_EXTRA,
    INF_COPY_MATCH,
    INF_GZ_TRAILER,
    INF_MEMBER_END,
    INF_DONE,
    INF_ERROR
};

static int inf_need_bits(
    utility_inflate_t   *s,
    unsigned int         nbits,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_pos
) {
    while (s->bit_cnt < nbits) {
        if (*in_pos >= in_len) {
            return 0;
        }
        s->bit_buf |= ((uint32_t)in_buf[*in_pos]) << s->bit_cnt;
        s->bit_cnt += 8U;
        (*in_pos)++;
    }
    return 1;
}

static unsigned int inf_take_bits(utility_inflate_t *s, unsigned int nbits) {
    unsigned int mask = (nbits >= 32U) ? 0xFFFFFFFFU : ((1U << nbits) - 1U);
    unsigned int val = (unsigned int)(s->bit_buf & mask);
    s->bit_buf >>= nbits;
    s->bit_cnt -= nbits;
    return val;
}

static void inf_align_byte(utility_inflate_t *s) {
    unsigned int drop = s->bit_cnt & 7U;
    if (drop > 0U) {
        s->bit_buf >>= drop;
        s->bit_cnt -= drop;
    }
}

/*
 * Incremental 1-bit-at-a-time canonical Huffman decoder.
 * Returns:
 *   >= 0 : decoded symbol
 *   -1   : need more input (cursor preserved in s->huff_code / s->huff_len)
 *   -2   : corrupt bitstream
 */
static int inf_decode_huff(
    utility_inflate_t          *s,
    const utility_huff_table_t *tab,
    const unsigned char        *in_buf,
    size_t                      in_len,
    size_t                     *in_pos
) {
    if (tab->max_bits == 0U) {
        return -2;
    }

    while (s->huff_len < tab->max_bits) {
        unsigned int bit;
        unsigned int cnt;
        unsigned int first;

        if (!inf_need_bits(s, 1U, in_buf, in_len, in_pos)) {
            return -1;
        }
        bit = inf_take_bits(s, 1U);
        s->huff_code = (s->huff_code << 1) | bit;
        s->huff_len++;

        cnt = (unsigned int)tab->count[s->huff_len];
        first = (unsigned int)tab->first_code[s->huff_len];
        if (cnt > 0U && s->huff_code >= first && (s->huff_code - first) < cnt) {
            unsigned int idx = (unsigned int)tab->first_sym[s->huff_len] + (s->huff_code - first);
            unsigned int sym = (unsigned int)tab->symbols[idx];
            s->huff_code = 0U;
            s->huff_len = 0U;
            return (int)sym;
        }
    }

    s->huff_code = 0U;
    s->huff_len = 0U;
    return -2;
}

static void inf_gz_advance_after_hdr(utility_inflate_t *s) {
    if (s->gz_flags & 0x04U) {
        s->state = INF_GZ_XLEN;
        s->tmp_pos = 0U;
    } else if (s->gz_flags & 0x08U) {
        s->state = INF_GZ_FNAME;
    } else if (s->gz_flags & 0x10U) {
        s->state = INF_GZ_FCOMMENT;
    } else if (s->gz_flags & 0x02U) {
        s->state = INF_GZ_FHCRC;
        s->tmp_pos = 0U;
    } else {
        s->state = INF_BLK_HDR;
    }
}

static void inf_reset_member(utility_inflate_t *s) {
    s->bfinal = 0;
    s->bit_buf = 0UL;
    s->bit_cnt = 0U;
    s->hdr_pos = 0U;
    s->gz_flags = 0U;
    s->gz_xlen = 0U;
    s->tmp_pos = 0U;
    s->crc32 = 0UL;
    s->isize = 0UL;
    s->stored_rem = 0U;
    s->huff_code = 0U;
    s->huff_len = 0U;
    s->match_len = 0U;
    s->match_dist = 0U;
    s->win_pos = 0U;
    s->win_filled = 0UL;
    s->state = (s->mode == UTILITY_DEFLATE_MODE_GZIP) ? INF_GZ_HDR : INF_BLK_HDR;
}

void utility_inflate_init(utility_inflate_t *s, utility_deflate_mode_t mode) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    crc32_init_table();
    inf_reset_member(s);
}

static void inf_emit_byte(
    utility_inflate_t *s,
    unsigned char      b,
    unsigned char     *out_buf,
    size_t            *out_pos
) {
    out_buf[(*out_pos)++] = b;
    s->window[s->win_pos] = b;
    s->win_pos = (s->win_pos + 1U) & UTILITY_DEFLATE_WIN_MASK;
    if (s->win_filled < UTILITY_DEFLATE_WIN_SIZE) {
        s->win_filled++;
    }
    if (s->mode == UTILITY_DEFLATE_MODE_GZIP) {
        s->crc32 = utility_crc32_update(s->crc32, &b, 1U);
        s->isize++;
    }
}

utility_deflate_status_t utility_inflate_step(
    utility_inflate_t   *s,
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
    utility_deflate_status_t rc = UTILITY_DEFLATE_OK;

    if (in_consumed) *in_consumed = 0U;
    if (out_produced) *out_produced = 0U;
    if (!s || (!in_buf && in_len > 0U) || (!out_buf && out_cap > 0U)) {
        return UTILITY_DEFLATE_ERR_INVAL;
    }

    for (;;) {
        switch (s->state) {
            case INF_GZ_HDR:
                while (s->hdr_pos < 10U && in_pos < in_len) {
                    s->hdr_buf[s->hdr_pos++] = in_buf[in_pos++];
                }
                if (s->hdr_pos < 10U) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                if (s->hdr_buf[0] != 0x1FU || s->hdr_buf[1] != 0x8BU || s->hdr_buf[2] != 8U) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                if ((s->hdr_buf[3] & 0xE0U) != 0U) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                s->gz_flags = s->hdr_buf[3];
                inf_gz_advance_after_hdr(s);
                break;

            case INF_GZ_XLEN:
                while (s->tmp_pos < 2U && in_pos < in_len) {
                    s->tmp_buf[s->tmp_pos++] = in_buf[in_pos++];
                }
                if (s->tmp_pos < 2U) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                s->gz_xlen = (unsigned int)s->tmp_buf[0] | ((unsigned int)s->tmp_buf[1] << 8);
                s->gz_flags &= (unsigned char)~0x04U;
                if (s->gz_xlen > 0U) {
                    s->state = INF_GZ_EXTRA;
                } else {
                    inf_gz_advance_after_hdr(s);
                }
                break;

            case INF_GZ_EXTRA:
                while (s->gz_xlen > 0U && in_pos < in_len) {
                    in_pos++;
                    s->gz_xlen--;
                }
                if (s->gz_xlen > 0U) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                inf_gz_advance_after_hdr(s);
                break;

            case INF_GZ_FNAME:
                while (in_pos < in_len) {
                    if (in_buf[in_pos++] == 0U) {
                        s->gz_flags &= (unsigned char)~0x08U;
                        inf_gz_advance_after_hdr(s);
                        break;
                    }
                }
                if (s->state == INF_GZ_FNAME) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                break;

            case INF_GZ_FCOMMENT:
                while (in_pos < in_len) {
                    if (in_buf[in_pos++] == 0U) {
                        s->gz_flags &= (unsigned char)~0x10U;
                        inf_gz_advance_after_hdr(s);
                        break;
                    }
                }
                if (s->state == INF_GZ_FCOMMENT) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                break;

            case INF_GZ_FHCRC:
                while (s->tmp_pos < 2U && in_pos < in_len) {
                    s->tmp_buf[s->tmp_pos++] = in_buf[in_pos++];
                }
                if (s->tmp_pos < 2U) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                s->gz_flags &= (unsigned char)~0x02U;
                inf_gz_advance_after_hdr(s);
                break;

            case INF_BLK_HDR: {
                unsigned int hdr;
                unsigned int btype;
                if (!inf_need_bits(s, 3U, in_buf, in_len, &in_pos)) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                hdr = inf_take_bits(s, 3U);
                s->bfinal = (int)(hdr & 1U);
                btype = (hdr >> 1) & 3U;

                if (btype == 0U) {
                    inf_align_byte(s);
                    s->tmp_pos = 0U;
                    s->state = INF_STORED_LEN;
                } else if (btype == 1U) {
                    huff_build_fixed(&s->lit_tab, &s->dist_tab);
                    s->huff_code = 0U;
                    s->huff_len = 0U;
                    s->state = INF_HUFF_LIT;
                } else if (btype == 2U) {
                    s->state = INF_DYN_HDR;
                } else {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                break;
            }

            case INF_STORED_LEN: {
                unsigned int blen;
                unsigned int nlen;
                while (s->tmp_pos < 4U) {
                    if (s->bit_cnt >= 8U) {
                        s->tmp_buf[s->tmp_pos++] = (unsigned char)inf_take_bits(s, 8U);
                    } else if (in_pos < in_len) {
                        s->tmp_buf[s->tmp_pos++] = in_buf[in_pos++];
                    } else {
                        rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                        goto done;
                    }
                }
                blen = (unsigned int)s->tmp_buf[0] | ((unsigned int)s->tmp_buf[1] << 8);
                nlen = (unsigned int)s->tmp_buf[2] | ((unsigned int)s->tmp_buf[3] << 8);
                if ((blen ^ 0xFFFFU) != nlen) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                s->stored_rem = blen;
                if (blen == 0U) {
                    if (s->bfinal) {
                        inf_align_byte(s);
                        if (s->mode == UTILITY_DEFLATE_MODE_GZIP) {
                            s->tmp_pos = 0U;
                            s->state = INF_GZ_TRAILER;
                        } else {
                            s->state = INF_DONE;
                        }
                    } else {
                        s->state = INF_BLK_HDR;
                    }
                } else {
                    s->state = INF_STORED_DATA;
                }
                break;
            }

            case INF_STORED_DATA:
                while (s->stored_rem > 0U) {
                    unsigned char b;
                    if (out_pos >= out_cap) {
                        rc = UTILITY_DEFLATE_OUT_FULL;
                        goto done;
                    }
                    if (s->bit_cnt >= 8U) {
                        b = (unsigned char)inf_take_bits(s, 8U);
                    } else if (in_pos < in_len) {
                        b = in_buf[in_pos++];
                    } else {
                        rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                        goto done;
                    }
                    inf_emit_byte(s, b, out_buf, &out_pos);
                    s->stored_rem--;
                }
                if (s->bfinal) {
                    inf_align_byte(s);
                    if (s->mode == UTILITY_DEFLATE_MODE_GZIP) {
                        s->tmp_pos = 0U;
                        s->state = INF_GZ_TRAILER;
                    } else {
                        s->state = INF_DONE;
                    }
                } else {
                    s->state = INF_BLK_HDR;
                }
                break;

            case INF_DYN_HDR:
                if (!inf_need_bits(s, 14U, in_buf, in_len, &in_pos)) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                s->hlit = inf_take_bits(s, 5U) + 257U;
                s->hdist = inf_take_bits(s, 5U) + 1U;
                s->hclen = inf_take_bits(s, 4U) + 4U;
                if (s->hlit > 286U || s->hdist > 30U || s->hclen > 19U) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                memset(s->cl_lens, 0, sizeof(s->cl_lens));
                s->dyn_idx = 0U;
                s->state = INF_DYN_CL_LENS;
                break;

            case INF_DYN_CL_LENS:
                while (s->dyn_idx < s->hclen) {
                    if (!inf_need_bits(s, 3U, in_buf, in_len, &in_pos)) {
                        rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                        goto done;
                    }
                    s->cl_lens[k_cl_order[s->dyn_idx++]] = (unsigned char)inf_take_bits(s, 3U);
                }
                if (huff_build(&s->cl_tab, s->cl_lens, 19U, 0) != 0) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                memset(s->code_lens, 0, sizeof(s->code_lens));
                s->dyn_idx = 0U;
                s->huff_code = 0U;
                s->huff_len = 0U;
                s->state = INF_DYN_CODES;
                break;

            case INF_DYN_CODES:
                while (s->dyn_idx < s->hlit + s->hdist) {
                    int sym = inf_decode_huff(s, &s->cl_tab, in_buf, in_len, &in_pos);
                    if (sym == -1) {
                        rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                        goto done;
                    }
                    if (sym < 0) {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                    if (sym < 16) {
                        s->code_lens[s->dyn_idx++] = (unsigned char)sym;
                    } else if (sym == 16) {
                        if (s->dyn_idx == 0U) {
                            s->state = INF_ERROR;
                            rc = UTILITY_DEFLATE_ERR_CORRUPT;
                            goto done;
                        }
                        s->rep_sym = (unsigned int)s->code_lens[s->dyn_idx - 1U];
                        s->rep_extra_bits = 2U;
                        s->rep_base = 3U;
                        s->state = INF_DYN_CODES_REP;
                        break;
                    } else if (sym == 17) {
                        s->rep_sym = 0U;
                        s->rep_extra_bits = 3U;
                        s->rep_base = 3U;
                        s->state = INF_DYN_CODES_REP;
                        break;
                    } else if (sym == 18) {
                        s->rep_sym = 0U;
                        s->rep_extra_bits = 7U;
                        s->rep_base = 11U;
                        s->state = INF_DYN_CODES_REP;
                        break;
                    } else {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                }
                if (s->state == INF_DYN_CODES) {
                    /* EOB symbol 256 must have a non-zero code length */
                    if (s->code_lens[256] == 0U) {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                    if (huff_build(&s->lit_tab, s->code_lens, s->hlit, 0) != 0) {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                    if (huff_build(&s->dist_tab, s->code_lens + s->hlit, s->hdist, 1) != 0) {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                    s->huff_code = 0U;
                    s->huff_len = 0U;
                    s->state = INF_HUFF_LIT;
                }
                break;

            case INF_DYN_CODES_REP: {
                unsigned int rep_cnt;
                unsigned int k;
                if (!inf_need_bits(s, s->rep_extra_bits, in_buf, in_len, &in_pos)) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                rep_cnt = s->rep_base + inf_take_bits(s, s->rep_extra_bits);
                if (s->dyn_idx + rep_cnt > s->hlit + s->hdist) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                for (k = 0U; k < rep_cnt; k++) {
                    s->code_lens[s->dyn_idx++] = (unsigned char)s->rep_sym;
                }
                s->state = INF_DYN_CODES;
                break;
            }

            case INF_HUFF_LIT: {
                int sym;
                if (out_pos >= out_cap) {
                    rc = UTILITY_DEFLATE_OUT_FULL;
                    goto done;
                }
                sym = inf_decode_huff(s, &s->lit_tab, in_buf, in_len, &in_pos);
                if (sym == -1) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                if (sym < 0) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                if (sym < 256) {
                    inf_emit_byte(s, (unsigned char)sym, out_buf, &out_pos);
                } else if (sym == 256) {
                    if (s->bfinal) {
                        inf_align_byte(s);
                        if (s->mode == UTILITY_DEFLATE_MODE_GZIP) {
                            s->tmp_pos = 0U;
                            s->state = INF_GZ_TRAILER;
                        } else {
                            s->state = INF_DONE;
                        }
                    } else {
                        s->state = INF_BLK_HDR;
                    }
                } else if (sym <= 285) {
                    unsigned int lidx = (unsigned int)(sym - 257);
                    s->cur_len_sym = lidx;
                    s->match_len = (unsigned int)k_len_base[lidx];
                    s->cur_len_extra_bits = (unsigned int)k_len_extra[lidx];
                    if (s->cur_len_extra_bits > 0U) {
                        s->state = INF_HUFF_LEN_EXTRA;
                    } else {
                        s->huff_code = 0U;
                        s->huff_len = 0U;
                        s->state = INF_HUFF_DIST;
                    }
                } else {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                break;
            }

            case INF_HUFF_LEN_EXTRA:
                if (!inf_need_bits(s, s->cur_len_extra_bits, in_buf, in_len, &in_pos)) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                s->match_len += inf_take_bits(s, s->cur_len_extra_bits);
                s->huff_code = 0U;
                s->huff_len = 0U;
                s->state = INF_HUFF_DIST;
                break;

            case INF_HUFF_DIST: {
                int dsym = inf_decode_huff(s, &s->dist_tab, in_buf, in_len, &in_pos);
                if (dsym == -1) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                if (dsym < 0 || dsym >= 30) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                s->cur_dist_sym = (unsigned int)dsym;
                s->match_dist = (unsigned int)k_dist_base[dsym];
                s->cur_dist_extra_bits = (unsigned int)k_dist_extra[dsym];
                if (s->cur_dist_extra_bits > 0U) {
                    s->state = INF_HUFF_DIST_EXTRA;
                } else {
                    if ((uint32_t)s->match_dist > s->win_filled) {
                        s->state = INF_ERROR;
                        rc = UTILITY_DEFLATE_ERR_CORRUPT;
                        goto done;
                    }
                    s->state = INF_COPY_MATCH;
                }
                break;
            }

            case INF_HUFF_DIST_EXTRA:
                if (!inf_need_bits(s, s->cur_dist_extra_bits, in_buf, in_len, &in_pos)) {
                    rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                    goto done;
                }
                s->match_dist += inf_take_bits(s, s->cur_dist_extra_bits);
                if (s->match_dist == 0U || (uint32_t)s->match_dist > s->win_filled) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                s->state = INF_COPY_MATCH;
                break;

            case INF_COPY_MATCH:
                while (s->match_len > 0U) {
                    unsigned int src_pos;
                    unsigned char b;
                    if (out_pos >= out_cap) {
                        rc = UTILITY_DEFLATE_OUT_FULL;
                        goto done;
                    }
                    src_pos = (s->win_pos - s->match_dist) & UTILITY_DEFLATE_WIN_MASK;
                    b = s->window[src_pos];
                    inf_emit_byte(s, b, out_buf, &out_pos);
                    s->match_len--;
                }
                s->huff_code = 0U;
                s->huff_len = 0U;
                s->state = INF_HUFF_LIT;
                break;

            case INF_GZ_TRAILER: {
                uint32_t want_crc;
                uint32_t want_isize;
                while (s->tmp_pos < 8U) {
                    if (s->bit_cnt >= 8U) {
                        s->tmp_buf[s->tmp_pos++] = (unsigned char)inf_take_bits(s, 8U);
                    } else if (in_pos < in_len) {
                        s->tmp_buf[s->tmp_pos++] = in_buf[in_pos++];
                    } else {
                        rc = finish ? UTILITY_DEFLATE_ERR_TRUNCATED : UTILITY_DEFLATE_NEED_INPUT;
                        goto done;
                    }
                }
                want_crc = read_le32(s->tmp_buf);
                want_isize = read_le32(s->tmp_buf + 4);
                if (want_crc != s->crc32 || want_isize != s->isize) {
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CHECKSUM;
                    goto done;
                }
                s->state = INF_MEMBER_END;
                break;
            }

            case INF_MEMBER_END:
                if (in_pos < in_len) {
                    /* Support concatenated multi-member GZIP streams (RFC 1952 Section 2.2) */
                    if (in_buf[in_pos] == 0x1FU) {
                        inf_reset_member(s);
                        break;
                    }
                    s->state = INF_ERROR;
                    rc = UTILITY_DEFLATE_ERR_CORRUPT;
                    goto done;
                }
                if (finish) {
                    s->state = INF_DONE;
                    rc = UTILITY_DEFLATE_STREAM_END;
                    goto done;
                }
                rc = UTILITY_DEFLATE_NEED_INPUT;
                goto done;

            case INF_DONE:
                rc = UTILITY_DEFLATE_STREAM_END;
                goto done;

            default:
                rc = UTILITY_DEFLATE_ERR_CORRUPT;
                goto done;
        }
    }

done:
    if (in_consumed) *in_consumed = in_pos;
    if (out_produced) *out_produced = out_pos;
    return rc;
}

/* --- 5. Streaming Deflate (LZ77 Hash-Chain + Fixed/Stored Huffman Encoder) --- */

enum {
    DEF_ST_INIT = 0,
    DEF_ST_RUN,
    DEF_ST_FLUSHING,
    DEF_ST_DONE
};

static unsigned int def_rev_bits(unsigned int code, unsigned int nbits) {
    unsigned int r = 0U;
    unsigned int i;
    for (i = 0U; i < nbits; i++) {
        r = (r << 1) | (code & 1U);
        code >>= 1;
    }
    return r;
}

static size_t def_out_avail(const utility_deflate_t *s) {
    return s->out_wr - s->out_rd;
}

static size_t def_out_free(const utility_deflate_t *s) {
    return UTILITY_DEFLATE_OUT_BUF_SZ - s->out_wr;
}

static void def_out_compact(utility_deflate_t *s) {
    size_t rem;
    if (s->out_rd == 0U) {
        return;
    }
    rem = s->out_wr - s->out_rd;
    if (rem > 0U) {
        memmove(s->out_buf, s->out_buf + s->out_rd, rem);
    }
    s->out_rd = 0U;
    s->out_wr = rem;
}

static void def_push_byte(utility_deflate_t *s, unsigned char b) {
    if (s->out_wr < UTILITY_DEFLATE_OUT_BUF_SZ) {
        s->out_buf[s->out_wr++] = b;
    }
}

static void def_put_bits(utility_deflate_t *s, unsigned int val, unsigned int nbits) {
    s->bit_buf |= ((uint32_t)val) << s->bit_cnt;
    s->bit_cnt += nbits;
    while (s->bit_cnt >= 8U) {
        def_push_byte(s, (unsigned char)(s->bit_buf & 0xFFU));
        s->bit_buf >>= 8;
        s->bit_cnt -= 8U;
    }
}

static void def_flush_bits(utility_deflate_t *s) {
    if (s->bit_cnt > 0U) {
        def_push_byte(s, (unsigned char)(s->bit_buf & 0xFFU));
        s->bit_buf = 0UL;
        s->bit_cnt = 0U;
    }
}

static void def_put_fixed_lit(utility_deflate_t *s, unsigned int sym) {
    unsigned int code;
    unsigned int nbits;
    if (sym <= 143U) {
        code = 0x30U + sym;
        nbits = 8U;
    } else if (sym <= 255U) {
        code = 0x190U + (sym - 144U);
        nbits = 9U;
    } else if (sym <= 279U) {
        code = sym - 256U;
        nbits = 7U;
    } else {
        code = 0xC0U + (sym - 280U);
        nbits = 8U;
    }
    def_put_bits(s, def_rev_bits(code, nbits), nbits);
}

static void def_put_fixed_match(utility_deflate_t *s, unsigned int length, unsigned int dist) {
    unsigned int li;
    unsigned int di;

    /* Find length code 257..285 */
    li = 28U;
    if (length < 258U) {
        for (li = 0U; li < 28U; li++) {
            if (length < k_len_base[li + 1U]) {
                break;
            }
        }
    }
    def_put_fixed_lit(s, 257U + li);
    if (k_len_extra[li] > 0U) {
        def_put_bits(s, length - k_len_base[li], (unsigned int)k_len_extra[li]);
    }

    /* Find distance code 0..29 */
    di = 29U;
    for (di = 0U; di < 29U; di++) {
        if (dist < k_dist_base[di + 1U]) {
            break;
        }
    }
    def_put_bits(s, def_rev_bits(di, 5U), 5U);
    if (k_dist_extra[di] > 0U) {
        def_put_bits(s, dist - k_dist_base[di], (unsigned int)k_dist_extra[di]);
    }
}

static unsigned int def_hash3(const unsigned char *p) {
    unsigned int h = ((unsigned int)p[0] << 8) ^ ((unsigned int)p[1] << 4) ^ (unsigned int)p[2];
    h = (h * 2654435761U) >> (32U - UTILITY_DEFLATE_HASH_BITS);
    return h & UTILITY_DEFLATE_HASH_MASK;
}

static void def_emit_gz_header(utility_deflate_t *s) {
    static const unsigned char k_gz_hdr[10] = {
        0x1FU, 0x8BU, 0x08U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x03U
    };
    unsigned int i;
    for (i = 0U; i < 10U; i++) {
        def_push_byte(s, k_gz_hdr[i]);
    }
    s->header_emitted = 1;
}

static void def_emit_gz_trailer(utility_deflate_t *s) {
    uint32_t c = s->crc32;
    uint32_t n = s->isize;
    def_push_byte(s, (unsigned char)(c & 0xFFU));
    def_push_byte(s, (unsigned char)((c >> 8) & 0xFFU));
    def_push_byte(s, (unsigned char)((c >> 16) & 0xFFU));
    def_push_byte(s, (unsigned char)((c >> 24) & 0xFFU));
    def_push_byte(s, (unsigned char)(n & 0xFFU));
    def_push_byte(s, (unsigned char)((n >> 8) & 0xFFU));
    def_push_byte(s, (unsigned char)((n >> 16) & 0xFFU));
    def_push_byte(s, (unsigned char)((n >> 24) & 0xFFU));
    s->trailer_emitted = 1;
}

/*
 * Compress the pending chunk in in_win[hist_len .. hist_len + pend_len) as a
 * single Fixed-Huffman (BTYPE=01) block, keeping chunks <= 8192 bytes so worst-
 * case fixed-Huffman expansion (9/8 * 8192 + 16 < 9300 bytes) always fits
 * comfortably inside the 16 KB out_buf staging area.
 */
#define DEF_MAX_CHUNK 8192U

static void def_compress_chunk(utility_deflate_t *s, int is_final) {
    unsigned int start = s->hist_len;
    unsigned int end = s->hist_len + s->pend_len;
    unsigned int pos = start;
    unsigned int i;

    /* Block header: BFINAL (1 bit) + BTYPE=01 (2 bits -> value 1) */
    def_put_bits(s, (unsigned int)(is_final ? 1U : 0U) | (1U << 1), 3U);

    while (pos < end) {
        unsigned int best_len = 0U;
        unsigned int best_dist = 0U;

        if (pos + 3U <= end) {
            unsigned int h = def_hash3(s->in_win + pos);
            int cur = s->head[h];
            unsigned int chain = 0U;
            unsigned int max_len = end - pos;
            if (max_len > 258U) {
                max_len = 258U;
            }

            s->prev[pos] = cur;
            s->head[h] = (int)pos;

            while (cur >= 0 && chain < 32U) {
                unsigned int dist = pos - (unsigned int)cur;
                if (dist == 0U || dist > UTILITY_DEFLATE_WIN_SIZE) {
                    break;
                }
                if (s->in_win[(unsigned int)cur + best_len] == s->in_win[pos + best_len] &&
                    s->in_win[(unsigned int)cur] == s->in_win[pos]) {
                    unsigned int mlen = 1U;
                    while (mlen < max_len &&
                           s->in_win[(unsigned int)cur + mlen] == s->in_win[pos + mlen]) {
                        mlen++;
                    }
                    if (mlen >= 3U && mlen > best_len) {
                        best_len = mlen;
                        best_dist = dist;
                        if (best_len == max_len) {
                            break;
                        }
                    }
                }
                cur = s->prev[(unsigned int)cur];
                chain++;
            }
        }

        if (best_len >= 3U) {
            def_put_fixed_match(s, best_len, best_dist);
            /* Insert intermediate positions into hash chain */
            for (i = 1U; i < best_len; i++) {
                if (pos + i + 3U <= end) {
                    unsigned int h2 = def_hash3(s->in_win + pos + i);
                    s->prev[pos + i] = s->head[h2];
                    s->head[h2] = (int)(pos + i);
                }
            }
            pos += best_len;
        } else {
            def_put_fixed_lit(s, (unsigned int)s->in_win[pos]);
            pos++;
        }
    }

    /* Emit End-of-Block symbol 256 */
    def_put_fixed_lit(s, 256U);

    if (is_final) {
        def_flush_bits(s);
    }

    /* Slide window so hist_len never exceeds 32 KB */
    s->hist_len += s->pend_len;
    s->pend_len = 0U;
    if (s->hist_len >= UTILITY_DEFLATE_WIN_SIZE + DEF_MAX_CHUNK) {
        unsigned int shift = s->hist_len - UTILITY_DEFLATE_WIN_SIZE;
        memmove(s->in_win, s->in_win + shift, UTILITY_DEFLATE_WIN_SIZE);
        for (i = 0U; i < UTILITY_DEFLATE_HASH_SIZE; i++) {
            s->head[i] = (s->head[i] >= (int)shift) ? (s->head[i] - (int)shift) : -1;
        }
        for (i = 0U; i < UTILITY_DEFLATE_WIN_SIZE; i++) {
            int pval = s->prev[i + shift];
            s->prev[i] = (pval >= (int)shift) ? (pval - (int)shift) : -1;
        }
        s->hist_len = UTILITY_DEFLATE_WIN_SIZE;
    }
}

static size_t def_drain_out(utility_deflate_t *s, unsigned char *out_buf, size_t out_cap) {
    size_t avail = def_out_avail(s);
    size_t take = (avail < out_cap) ? avail : out_cap;
    if (take > 0U) {
        memcpy(out_buf, s->out_buf + s->out_rd, take);
        s->out_rd += take;
        if (s->out_rd == s->out_wr) {
            s->out_rd = 0U;
            s->out_wr = 0U;
        }
    }
    return take;
}

void utility_deflate_init(utility_deflate_t *s, utility_deflate_mode_t mode) {
    unsigned int i;
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    s->state = DEF_ST_INIT;
    for (i = 0U; i < UTILITY_DEFLATE_HASH_SIZE; i++) {
        s->head[i] = -1;
    }
    for (i = 0U; i < UTILITY_DEFLATE_WIN_SIZE * 2U; i++) {
        s->prev[i] = -1;
    }
    crc32_init_table();
}

utility_deflate_status_t utility_deflate_step(
    utility_deflate_t   *s,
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
        return UTILITY_DEFLATE_ERR_INVAL;
    }

    if (s->state == DEF_ST_INIT) {
        if (s->mode == UTILITY_DEFLATE_MODE_GZIP && !s->header_emitted) {
            def_emit_gz_header(s);
        }
        s->state = DEF_ST_RUN;
    }

    for (;;) {
        /* Drain staged output first */
        if (def_out_avail(s) > 0U) {
            size_t n = def_drain_out(s, out_buf + out_pos, out_cap - out_pos);
            out_pos += n;
            if (def_out_avail(s) > 0U) {
                if (in_consumed) *in_consumed = in_pos;
                if (out_produced) *out_produced = out_pos;
                return UTILITY_DEFLATE_OUT_FULL;
            }
        }

        if (s->state == DEF_ST_DONE) {
            if (in_consumed) *in_consumed = in_pos;
            if (out_produced) *out_produced = out_pos;
            return UTILITY_DEFLATE_STREAM_END;
        }

        /* Accept input into pending chunk up to DEF_MAX_CHUNK */
        if (in_pos < in_len && s->pend_len < DEF_MAX_CHUNK) {
            size_t room = (size_t)(DEF_MAX_CHUNK - s->pend_len);
            size_t avail = in_len - in_pos;
            size_t take = (avail < room) ? avail : room;
            memcpy(s->in_win + s->hist_len + s->pend_len, in_buf + in_pos, take);
            if (s->mode == UTILITY_DEFLATE_MODE_GZIP) {
                s->crc32 = utility_crc32_update(s->crc32, in_buf + in_pos, take);
                s->isize += (uint32_t)take;
            }
            s->pend_len += (unsigned int)take;
            in_pos += take;
        }

        /* Emit a compressed block when chunk is full or finishing */
        if (s->pend_len >= DEF_MAX_CHUNK) {
            def_out_compact(s);
            if (def_out_free(s) < 12000U) {
                if (in_consumed) *in_consumed = in_pos;
                if (out_produced) *out_produced = out_pos;
                return UTILITY_DEFLATE_OUT_FULL;
            }
            def_compress_chunk(s, 0);
            continue;
        }

        if (finish && in_pos == in_len) {
            def_out_compact(s);
            if (def_out_free(s) < 12000U) {
                if (in_consumed) *in_consumed = in_pos;
                if (out_produced) *out_produced = out_pos;
                return UTILITY_DEFLATE_OUT_FULL;
            }
            def_compress_chunk(s, 1);
            if (s->mode == UTILITY_DEFLATE_MODE_GZIP && !s->trailer_emitted) {
                def_emit_gz_trailer(s);
            }
            s->state = DEF_ST_DONE;
            continue;
        }

        /* Need more input */
        if (in_consumed) *in_consumed = in_pos;
        if (out_produced) *out_produced = out_pos;
        return UTILITY_DEFLATE_NEED_INPUT;
    }
}
