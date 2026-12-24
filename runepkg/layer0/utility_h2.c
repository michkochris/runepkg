/******************************************************************************
- Filename:    utility_h2.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Layer 0 pure ANSI C89 clean-room HTTP/2 (RFC 9113) engine,
               HPACK (RFC 7541) static/Huffman/FIFO dynamic table codec,
               SETTINGS_MAX_CONCURRENT_STREAMS pacing, and unified non-blocking
               full-duplex POLLIN|POLLOUT stream multiplexer.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_h2.h"

#include <sys/socket.h>
#include <poll.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* --- RFC 7541 Appendix A: Static Table (Indices 1..61) --- */

typedef struct {
    const char *name;
    const char *value;
} hpack_static_t;

static const hpack_static_t g_hpack_static[62] = {
    { "", "" }, /* 0 unused */
    { ":authority", "" },
    { ":method", "GET" },
    { ":method", "POST" },
    { ":path", "/" },
    { ":path", "/index.html" },
    { ":scheme", "http" },
    { ":scheme", "https" },
    { ":status", "200" },
    { ":status", "204" },
    { ":status", "206" },
    { ":status", "304" },
    { ":status", "400" },
    { ":status", "404" },
    { ":status", "500" },
    { "accept-charset", "" },
    { "accept-encoding", "gzip, deflate" },
    { "accept-language", "" },
    { "accept-ranges", "" },
    { "accept", "" },
    { "access-control-allow-origin", "" },
    { "age", "" },
    { "allow", "" },
    { "authorization", "" },
    { "cache-control", "" },
    { "content-disposition", "" },
    { "content-encoding", "" },
    { "content-language", "" },
    { "content-length", "" },
    { "content-location", "" },
    { "content-range", "" },
    { "content-type", "" },
    { "cookie", "" },
    { "date", "" },
    { "etag", "" },
    { "expect", "" },
    { "expires", "" },
    { "from", "" },
    { "host", "" },
    { "if-match", "" },
    { "if-modified-since", "" },
    { "if-none-match", "" },
    { "if-range", "" },
    { "if-unmodified-since", "" },
    { "last-modified", "" },
    { "link", "" },
    { "location", "" },
    { "max-forwards", "" },
    { "proxy-authenticate", "" },
    { "proxy-authorization", "" },
    { "range", "" },
    { "referer", "" },
    { "refresh", "" },
    { "retry-after", "" },
    { "server", "" },
    { "set-cookie", "" },
    { "strict-transport-security", "" },
    { "transfer-encoding", "" },
    { "user-agent", "" },
    { "vary", "" },
    { "via", "" },
    { "www-authenticate", "" }
};

/* --- RFC 7541 Appendix B: Huffman Code Table (257 symbols: 0..255 + EOS) --- */

typedef struct {
    uint32_t code;
    uint8_t  nbits;
} hpack_huff_sym_t;

static const hpack_huff_sym_t g_hpack_huff[257] = {
    { 0x1ff8UL, 13 }, { 0x7fffd8UL, 23 }, { 0xfffffe2UL, 28 }, { 0xfffffe3UL, 28 },
    { 0xfffffe4UL, 28 }, { 0xfffffe5UL, 28 }, { 0xfffffe6UL, 28 }, { 0xfffffe7UL, 28 },
    { 0xfffffe8UL, 28 }, { 0xffffeaUL, 24 }, { 0x3ffffffcUL, 30 }, { 0xfffffe9UL, 28 },
    { 0xfffffeaUL, 28 }, { 0x3ffffffdUL, 30 }, { 0xfffffebUL, 28 }, { 0xfffffecUL, 28 },
    { 0xfffffedUL, 28 }, { 0xfffffeeUL, 28 }, { 0xfffffefUL, 28 }, { 0xffffff0UL, 28 },
    { 0xffffff1UL, 28 }, { 0xffffff2UL, 28 }, { 0x3ffffffeUL, 30 }, { 0xffffff3UL, 28 },
    { 0xffffff4UL, 28 }, { 0xffffff5UL, 28 }, { 0xffffff6UL, 28 }, { 0xffffff7UL, 28 },
    { 0xffffff8UL, 28 }, { 0xffffff9UL, 28 }, { 0xffffffaUL, 28 }, { 0xffffffbUL, 28 },
    { 0x14UL, 6 }, { 0x3f8UL, 10 }, { 0x3f9UL, 10 }, { 0xffaUL, 12 },
    { 0x1ff9UL, 13 }, { 0x15UL, 6 }, { 0xf8UL, 8 }, { 0x7faUL, 11 },
    { 0x3faUL, 10 }, { 0x3fbUL, 10 }, { 0xf9UL, 8 }, { 0x7fbUL, 11 },
    { 0xfaUL, 8 }, { 0x16UL, 6 }, { 0x17UL, 6 }, { 0x18UL, 6 },
    { 0x0UL, 5 }, { 0x1UL, 5 }, { 0x2UL, 5 }, { 0x19UL, 6 },
    { 0x1aUL, 6 }, { 0x1bUL, 6 }, { 0x1cUL, 6 }, { 0x1dUL, 6 },
    { 0x1eUL, 6 }, { 0x1fUL, 6 }, { 0x5cUL, 7 }, { 0xfbUL, 8 },
    { 0x7ffcUL, 15 }, { 0x20UL, 6 }, { 0xffbUL, 12 }, { 0x3fcUL, 10 },
    { 0x1ffaUL, 13 }, { 0x21UL, 6 }, { 0x5dUL, 7 }, { 0x5eUL, 7 },
    { 0x5fUL, 7 }, { 0x60UL, 7 }, { 0x61UL, 7 }, { 0x62UL, 7 },
    { 0x63UL, 7 }, { 0x64UL, 7 }, { 0x65UL, 7 }, { 0x66UL, 7 },
    { 0x67UL, 7 }, { 0x68UL, 7 }, { 0x69UL, 7 }, { 0x6aUL, 7 },
    { 0x6bUL, 7 }, { 0x6cUL, 7 }, { 0x6dUL, 7 }, { 0x6eUL, 7 },
    { 0x6fUL, 7 }, { 0x70UL, 7 }, { 0x71UL, 7 }, { 0x72UL, 7 },
    { 0xfcUL, 8 }, { 0x73UL, 7 }, { 0xfdUL, 8 }, { 0x1ffbUL, 13 },
    { 0x7fff0UL, 19 }, { 0x1ffcUL, 13 }, { 0x3ffcUL, 14 }, { 0x22UL, 6 },
    { 0x7ffdUL, 15 }, { 0x3UL, 5 }, { 0x23UL, 6 }, { 0x4UL, 5 },
    { 0x24UL, 6 }, { 0x5UL, 5 }, { 0x25UL, 6 }, { 0x26UL, 6 },
    { 0x27UL, 6 }, { 0x6UL, 5 }, { 0x74UL, 7 }, { 0x75UL, 7 },
    { 0x28UL, 6 }, { 0x29UL, 6 }, { 0x2aUL, 6 }, { 0x7UL, 5 },
    { 0x2bUL, 6 }, { 0x76UL, 7 }, { 0x2cUL, 6 }, { 0x8UL, 5 },
    { 0x9UL, 5 }, { 0x2dUL, 6 }, { 0x77UL, 7 }, { 0x78UL, 7 },
    { 0x79UL, 7 }, { 0x7aUL, 7 }, { 0x7bUL, 7 }, { 0x7ffeUL, 15 },
    { 0x7fcUL, 11 }, { 0x3ffdUL, 14 }, { 0x1ffdUL, 13 }, { 0xffffffcUL, 28 },
    { 0xfffe6UL, 20 }, { 0x3fffd2UL, 22 }, { 0xfffe7UL, 20 }, { 0xfffe8UL, 20 },
    { 0x3fffd3UL, 22 }, { 0x3fffd4UL, 22 }, { 0x3fffd5UL, 22 }, { 0x7fffd9UL, 23 },
    { 0x3fffd6UL, 22 }, { 0x7fffdaUL, 23 }, { 0x7fffdbUL, 23 }, { 0x7fffdcUL, 23 },
    { 0x7fffddUL, 23 }, { 0x7fffdeUL, 23 }, { 0xffffebUL, 24 }, { 0x7fffdfUL, 23 },
    { 0xffffecUL, 24 }, { 0xffffedUL, 24 }, { 0x3fffd7UL, 22 }, { 0x7fffe0UL, 23 },
    { 0xffffeeUL, 24 }, { 0x7fffe1UL, 23 }, { 0x7fffe2UL, 23 }, { 0x7fffe3UL, 23 },
    { 0x7fffe4UL, 23 }, { 0x1fffdcUL, 21 }, { 0x3fffd8UL, 22 }, { 0x7fffe5UL, 23 },
    { 0x3fffd9UL, 22 }, { 0x7fffe6UL, 23 }, { 0x7fffe7UL, 23 }, { 0xffffefUL, 24 },
    { 0x3fffdaUL, 22 }, { 0x1fffddUL, 21 }, { 0xfffe9UL, 20 }, { 0x3fffdbUL, 22 },
    { 0x3fffdcUL, 22 }, { 0x7fffe8UL, 23 }, { 0x7fffe9UL, 23 }, { 0x1fffdeUL, 21 },
    { 0x7fffeaUL, 23 }, { 0x3fffddUL, 22 }, { 0x3fffdeUL, 22 }, { 0xfffff0UL, 24 },
    { 0x1fffdfUL, 21 }, { 0x3fffdfUL, 22 }, { 0x7fffebUL, 23 }, { 0x7fffecUL, 23 },
    { 0x1fffe0UL, 21 }, { 0x1fffe1UL, 21 }, { 0x3fffe0UL, 22 }, { 0x1fffe2UL, 21 },
    { 0x7fffedUL, 23 }, { 0x3fffe1UL, 22 }, { 0x7fffeeUL, 23 }, { 0x7fffefUL, 23 },
    { 0xfffeaUL, 20 }, { 0x3fffe2UL, 22 }, { 0x3fffe3UL, 22 }, { 0x3fffe4UL, 22 },
    { 0x7ffff0UL, 23 }, { 0x3fffe5UL, 22 }, { 0x3fffe6UL, 22 }, { 0x7ffff1UL, 23 },
    { 0x3ffffe0UL, 26 }, { 0x3ffffe1UL, 26 }, { 0xfffebUL, 20 }, { 0x7fff1UL, 19 },
    { 0x3fffe7UL, 22 }, { 0x7ffff2UL, 23 }, { 0x3fffe8UL, 22 }, { 0x1ffffecUL, 25 },
    { 0x3ffffe2UL, 26 }, { 0x3ffffe3UL, 26 }, { 0x3ffffe4UL, 26 }, { 0x7ffffdeUL, 27 },
    { 0x7ffffdfUL, 27 }, { 0x3ffffe5UL, 26 }, { 0xfffff1UL, 24 }, { 0x1ffffedUL, 25 },
    { 0x7fff2UL, 19 }, { 0x1fffe3UL, 21 }, { 0x3ffffe6UL, 26 }, { 0x7ffffe0UL, 27 },
    { 0x7ffffe1UL, 27 }, { 0x3ffffe7UL, 26 }, { 0x7ffffe2UL, 27 }, { 0xfffff2UL, 24 },
    { 0x1fffe4UL, 21 }, { 0x1fffe5UL, 21 }, { 0x3ffffe8UL, 26 }, { 0x3ffffe9UL, 26 },
    { 0xffffffdUL, 28 }, { 0x7ffffe3UL, 27 }, { 0x7ffffe4UL, 27 }, { 0x7ffffe5UL, 27 },
    { 0xfffecUL, 20 }, { 0xfffff3UL, 24 }, { 0xfffedUL, 20 }, { 0x1fffe6UL, 21 },
    { 0x3fffe9UL, 22 }, { 0x1fffe7UL, 21 }, { 0x1fffe8UL, 21 }, { 0x7ffff3UL, 23 },
    { 0x3fffeaUL, 22 }, { 0x3fffebUL, 22 }, { 0x1ffffeeUL, 25 }, { 0x1ffffefUL, 25 },
    { 0xfffff4UL, 24 }, { 0xfffff5UL, 24 }, { 0x3ffffeaUL, 26 }, { 0x7ffff4UL, 23 },
    { 0x3ffffebUL, 26 }, { 0x7ffffe6UL, 27 }, { 0x3ffffecUL, 26 }, { 0x3ffffedUL, 26 },
    { 0x7ffffe7UL, 27 }, { 0x7ffffe8UL, 27 }, { 0x7ffffe9UL, 27 }, { 0x7ffffeaUL, 27 },
    { 0x7ffffebUL, 27 }, { 0xffffffeUL, 28 }, { 0x7ffffecUL, 27 }, { 0x7ffffedUL, 27 },
    { 0x7ffffeeUL, 27 }, { 0x7ffffefUL, 27 }, { 0x7fffff0UL, 27 }, { 0x3ffffeeUL, 26 },
    { 0x3fffffffUL, 30 } /* 256: EOS */
};

/* --- Frame Header Wire Helpers --- */

void utility_h2_encode_frame_hdr(
    unsigned char out[UTILITY_H2_FRAME_HDR_LEN],
    const utility_h2_frame_hdr_t *hdr
) {
    uint32_t sid = hdr->stream_id & 0x7FFFFFFFUL;
    out[0] = (unsigned char)((hdr->length >> 16) & 0xFFU);
    out[1] = (unsigned char)((hdr->length >> 8) & 0xFFU);
    out[2] = (unsigned char)(hdr->length & 0xFFU);
    out[3] = hdr->type;
    out[4] = hdr->flags;
    out[5] = (unsigned char)((sid >> 24) & 0x7FU);
    out[6] = (unsigned char)((sid >> 16) & 0xFFU);
    out[7] = (unsigned char)((sid >> 8) & 0xFFU);
    out[8] = (unsigned char)(sid & 0xFFU);
}

void utility_h2_decode_frame_hdr(
    const unsigned char in[UTILITY_H2_FRAME_HDR_LEN],
    utility_h2_frame_hdr_t *out
) {
    out->length = ((uint32_t)in[0] << 16) | ((uint32_t)in[1] << 8) | (uint32_t)in[2];
    out->type = in[3];
    out->flags = in[4];
    out->stream_id = (((uint32_t)(in[5] & 0x7FU)) << 24) |
                     ((uint32_t)in[6] << 16) |
                     ((uint32_t)in[7] << 8) |
                     (uint32_t)in[8];
}

/* --- RFC 7541 HPACK Dynamic Table (FIFO Oldest-First Eviction, §4.4 Compliant) --- */

void utility_hpack_init(utility_hpack_t *ctx, size_t max_table_size) {
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->hard_cap = (max_table_size > 0) ? max_table_size : UTILITY_H2_HPACK_DEFAULT_MAX_TABLE;
    ctx->max_size = ctx->hard_cap;
}

static void hpack_evict_to(utility_hpack_t *ctx, size_t target_max) {
    /*
     * Entries are stored newest at index 0, oldest at index (count - 1).
     * Evicting from the tail enforces strict FIFO (oldest-first) order.
     */
    while (ctx->count > 0 && ctx->cur_size > target_max) {
        size_t oldest = ctx->count - 1;
        ctx->cur_size -= ctx->entries[oldest].entry_size;
        ctx->count--;
    }
}

void utility_hpack_set_max_size(utility_hpack_t *ctx, size_t new_max_size) {
    if (!ctx) {
        return;
    }
    if (new_max_size > ctx->hard_cap) {
        new_max_size = ctx->hard_cap;
    }
    ctx->max_size = new_max_size;
    hpack_evict_to(ctx, ctx->max_size);
}

utility_error_t utility_hpack_dynamic_insert(
    utility_hpack_t *ctx,
    const char *name,
    size_t name_len,
    const char *value,
    size_t value_len
) {
    size_t entry_sz;

    if (!ctx || (!name && name_len > 0) || (!value && value_len > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    entry_sz = name_len + value_len + 32U;

    /*
     * RFC 7541 §4.4: Attempting to add an entry larger than the maximum size
     * causes the dynamic table to be emptied of all existing entries and
     * results in an empty dynamic table — NOT an error.
     */
    if (entry_sz > ctx->max_size) {
        ctx->count = 0;
        ctx->cur_size = 0;
        return UTILITY_SUCCESS;
    }

    /* Evict oldest entries FIFO until sufficient room exists */
    hpack_evict_to(ctx, ctx->max_size - entry_sz);

    /* Guard bounded slot array (evict oldest slot if full) */
    if (ctx->count >= UTILITY_H2_HPACK_MAX_ENTRIES) {
        ctx->cur_size -= ctx->entries[ctx->count - 1].entry_size;
        ctx->count--;
    }

    /* Truncation guard for fixed buffers: if too big for slot buffer, empty cleanly */
    if (name_len >= UTILITY_H2_HPACK_NAME_MAX || value_len >= UTILITY_H2_HPACK_VAL_MAX) {
        ctx->count = 0;
        ctx->cur_size = 0;
        return UTILITY_SUCCESS;
    }

    /* Shift existing entries down by 1 so newest sits at index 0 (HPACK index 62) */
    if (ctx->count > 0) {
        memmove(&ctx->entries[1], &ctx->entries[0], ctx->count * sizeof(ctx->entries[0]));
    }
    if (name_len > 0) {
        memcpy(ctx->entries[0].name, name, name_len);
    }
    ctx->entries[0].name[name_len] = '\0';
    if (value_len > 0) {
        memcpy(ctx->entries[0].value, value, value_len);
    }
    ctx->entries[0].value[value_len] = '\0';
    ctx->entries[0].name_len = name_len;
    ctx->entries[0].value_len = value_len;
    ctx->entries[0].entry_size = entry_sz;

    ctx->count++;
    ctx->cur_size += entry_sz;
    return UTILITY_SUCCESS;
}

utility_error_t utility_hpack_lookup(
    const utility_hpack_t *ctx,
    size_t index,
    const char **out_name,
    const char **out_value
) {
    if (index == 0) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (index <= 61U) {
        if (out_name) *out_name = g_hpack_static[index].name;
        if (out_value) *out_value = g_hpack_static[index].value;
        return UTILITY_SUCCESS;
    }
    if (!ctx) {
        return UTILITY_ERR_PROTOCOL;
    }
    index -= 62U;
    if (index >= ctx->count) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (out_name) *out_name = ctx->entries[index].name;
    if (out_value) *out_value = ctx->entries[index].value;
    return UTILITY_SUCCESS;
}

/* --- RFC 7541 Appendix B Huffman Decoder --- */

utility_error_t utility_hpack_huffman_decode(
    const unsigned char *src,
    size_t src_len,
    char *dst,
    size_t dst_cap,
    size_t *out_len
) {
    uint32_t acc = 0;
    unsigned int acc_bits = 0;
    size_t out_pos = 0;
    size_t i;

    if (out_len) {
        *out_len = 0;
    }
    if ((!src && src_len > 0) || !dst || dst_cap == 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    for (i = 0; i < src_len; i++) {
        int b;
        for (b = 7; b >= 0; b--) {
            unsigned int bit = (unsigned int)((src[i] >> b) & 1U);
            int sym;
            int matched = 0;

            if (acc_bits >= 30U) {
                return UTILITY_ERR_PROTOCOL;
            }
            acc = (acc << 1) | bit;
            acc_bits++;

            if (acc_bits < 5U) {
                continue;
            }
            for (sym = 0; sym < 257; sym++) {
                if ((unsigned int)g_hpack_huff[sym].nbits == acc_bits &&
                    g_hpack_huff[sym].code == acc) {
                    if (sym == 256) {
                        /* RFC 7541 §5.2: EOS symbol in string is a decoding error */
                        return UTILITY_ERR_PROTOCOL;
                    }
                    if (out_pos + 1U >= dst_cap) {
                        return UTILITY_ERROR_BUFFER_OVERFLOW;
                    }
                    dst[out_pos++] = (char)sym;
                    acc = 0;
                    acc_bits = 0;
                    matched = 1;
                    break;
                }
            }
            (void)matched;
        }
    }

    /* RFC 7541 §5.2: Remaining padding must be <= 7 bits and strictly all 1s */
    if (acc_bits > 7U) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (acc_bits > 0) {
        uint32_t expected_pad = (1UL << acc_bits) - 1UL;
        if (acc != expected_pad) {
            return UTILITY_ERR_PROTOCOL;
        }
    }

    dst[out_pos] = '\0';
    if (out_len) {
        *out_len = out_pos;
    }
    return UTILITY_SUCCESS;
}

/* --- RFC 7541 §5.1 Integer & §5.2 String Helpers --- */

static utility_error_t hpack_decode_int(
    const unsigned char *buf,
    size_t len,
    size_t *io_pos,
    unsigned int prefix_bits,
    size_t *out_val
) {
    uint32_t max_prefix;
    size_t val;
    unsigned int shift = 0;

    if (*io_pos >= len || prefix_bits < 1U || prefix_bits > 8U) {
        return UTILITY_ERR_PROTOCOL;
    }
    max_prefix = (1UL << prefix_bits) - 1UL;
    val = (size_t)(buf[(*io_pos)++] & max_prefix);
    if (val < (size_t)max_prefix) {
        *out_val = val;
        return UTILITY_SUCCESS;
    }

    for (;;) {
        unsigned char octet;
        size_t add;
        if (*io_pos >= len || shift >= 28U) {
            return UTILITY_ERR_PROTOCOL;
        }
        octet = buf[(*io_pos)++];
        add = (size_t)(octet & 0x7FU) << shift;
        val += add;
        shift += 7U;
        if ((octet & 0x80U) == 0) {
            break;
        }
    }
    *out_val = val;
    return UTILITY_SUCCESS;
}

static utility_error_t hpack_encode_int(
    unsigned char *buf,
    size_t cap,
    size_t *io_pos,
    unsigned char first_mask,
    unsigned int prefix_bits,
    size_t val
) {
    size_t max_prefix = ((size_t)1U << prefix_bits) - 1U;
    if (*io_pos >= cap) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    if (val < max_prefix) {
        buf[(*io_pos)++] = (unsigned char)(first_mask | (unsigned char)val);
        return UTILITY_SUCCESS;
    }
    buf[(*io_pos)++] = (unsigned char)(first_mask | (unsigned char)max_prefix);
    val -= max_prefix;
    while (val >= 128U) {
        if (*io_pos >= cap) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        buf[(*io_pos)++] = (unsigned char)((val & 0x7FU) | 0x80U);
        val >>= 7;
    }
    if (*io_pos >= cap) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    buf[(*io_pos)++] = (unsigned char)val;
    return UTILITY_SUCCESS;
}

static utility_error_t hpack_decode_str(
    const unsigned char *buf,
    size_t len,
    size_t *io_pos,
    char *dst,
    size_t dst_cap,
    size_t *out_len
) {
    int is_huff;
    size_t slen = 0;
    utility_error_t rc;

    if (*io_pos >= len) {
        return UTILITY_ERR_PROTOCOL;
    }
    is_huff = (buf[*io_pos] & 0x80U) ? 1 : 0;
    rc = hpack_decode_int(buf, len, io_pos, 7U, &slen);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (slen > len - *io_pos) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (is_huff) {
        rc = utility_hpack_huffman_decode(buf + *io_pos, slen, dst, dst_cap, out_len);
        *io_pos += slen;
        return rc;
    }
    if (slen + 1U > dst_cap) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    if (slen > 0) {
        memcpy(dst, buf + *io_pos, slen);
    }
    dst[slen] = '\0';
    *io_pos += slen;
    if (out_len) {
        *out_len = slen;
    }
    return UTILITY_SUCCESS;
}

static utility_error_t hpack_encode_str_lower(
    unsigned char *buf,
    size_t cap,
    size_t *io_pos,
    const char *s,
    int force_lower
) {
    size_t slen = strlen(s);
    size_t i;
    utility_error_t rc = hpack_encode_int(buf, cap, io_pos, 0x00U, 7U, slen);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (slen > cap - *io_pos) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    for (i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)s[i];
        if (force_lower && c >= 'A' && c <= 'Z') {
            c = (unsigned char)(c - 'A' + 'a');
        }
        buf[(*io_pos)++] = c;
    }
    return UTILITY_SUCCESS;
}

static utility_error_t hpack_emit_lit_indexed_name(
    unsigned char *buf,
    size_t cap,
    size_t *io_pos,
    size_t name_idx,
    const char *val
) {
    utility_error_t rc = hpack_encode_int(buf, cap, io_pos, 0x00U, 4U, name_idx);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    return hpack_encode_str_lower(buf, cap, io_pos, val, 0);
}

static utility_error_t hpack_emit_lit_pair(
    unsigned char *buf,
    size_t cap,
    size_t *io_pos,
    const char *name,
    const char *val
) {
    utility_error_t rc;
    if (*io_pos >= cap) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    buf[(*io_pos)++] = 0x00U; /* Literal without indexing, new name */
    rc = hpack_encode_str_lower(buf, cap, io_pos, name, 1);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    return hpack_encode_str_lower(buf, cap, io_pos, val, 0);
}

utility_error_t utility_hpack_encode_request(
    const char *method,
    const utility_http_url_t *url,
    const utility_http_header_t *extra_headers,
    size_t extra_count,
    int strip_sensitive,
    uint64_t range_start,
    unsigned char *out_buf,
    size_t out_cap,
    size_t *out_len
) {
    size_t pos = 0;
    char authority[UTILITY_HTTP_HOST_MAX + 16];
    int def_port;
    int has_ua = 0;
    size_t i;
    utility_error_t rc;

    if (!method || !url || !out_buf || !out_len) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    /* :method */
    if (strcmp(method, "GET") == 0) {
        rc = hpack_encode_int(out_buf, out_cap, &pos, 0x80U, 7U, 2U);
    } else if (strcmp(method, "POST") == 0) {
        rc = hpack_encode_int(out_buf, out_cap, &pos, 0x80U, 7U, 3U);
    } else {
        rc = hpack_emit_lit_indexed_name(out_buf, out_cap, &pos, 2U, method);
    }
    if (rc != UTILITY_SUCCESS) return rc;

    /* :scheme */
    if (url->is_https) {
        rc = hpack_encode_int(out_buf, out_cap, &pos, 0x80U, 7U, 7U);
    } else {
        rc = hpack_encode_int(out_buf, out_cap, &pos, 0x80U, 7U, 6U);
    }
    if (rc != UTILITY_SUCCESS) return rc;

    /* :authority */
    def_port = url->is_https ? 443 : 80;
    if ((int)url->port != def_port) {
        sprintf(authority, "%s:%u", url->host, (unsigned int)url->port);
    } else {
        strcpy(authority, url->host);
    }
    rc = hpack_emit_lit_indexed_name(out_buf, out_cap, &pos, 1U, authority);
    if (rc != UTILITY_SUCCESS) return rc;

    /* :path */
    if (strcmp(url->path, "/") == 0) {
        rc = hpack_encode_int(out_buf, out_cap, &pos, 0x80U, 7U, 4U);
    } else {
        rc = hpack_emit_lit_indexed_name(out_buf, out_cap, &pos, 4U, url->path);
    }
    if (rc != UTILITY_SUCCESS) return rc;

    /* Optional Range header */
    if (range_start > 0) {
        char range_val[64];
        sprintf(range_val, "bytes=%lu-", (unsigned long)range_start);
        rc = hpack_emit_lit_indexed_name(out_buf, out_cap, &pos, 50U, range_val);
        if (rc != UTILITY_SUCCESS) return rc;
    }

    for (i = 0; i < extra_count; i++) {
        if (!extra_headers || !extra_headers[i].name || !extra_headers[i].value) {
            continue;
        }
        if (strip_sensitive && utility_http_is_sensitive_header(extra_headers[i].name)) {
            continue;
        }
        /* RFC 9113 §8.2.2 forbids connection-specific headers in HTTP/2 */
        if (utility_http_ascii_ieq(extra_headers[i].name, "Connection") ||
            utility_http_ascii_ieq(extra_headers[i].name, "Keep-Alive") ||
            utility_http_ascii_ieq(extra_headers[i].name, "Transfer-Encoding") ||
            utility_http_ascii_ieq(extra_headers[i].name, "Upgrade") ||
            utility_http_ascii_ieq(extra_headers[i].name, "Host")) {
            continue;
        }
        if (utility_http_ascii_ieq(extra_headers[i].name, "User-Agent")) {
            has_ua = 1;
        }
        rc = hpack_emit_lit_pair(out_buf, out_cap, &pos, extra_headers[i].name, extra_headers[i].value);
        if (rc != UTILITY_SUCCESS) return rc;
    }

    if (!has_ua) {
        rc = hpack_emit_lit_indexed_name(out_buf, out_cap, &pos, 58U, "arch-utils/0.2");
        if (rc != UTILITY_SUCCESS) return rc;
    }

    *out_len = pos;
    return UTILITY_SUCCESS;
}

utility_error_t utility_hpack_decode_block(
    utility_hpack_t *ctx,
    const unsigned char *block,
    size_t block_len,
    utility_hpack_field_cb_fn cb,
    void *cb_ctx
) {
    size_t pos = 0;

    if (!ctx || (!block && block_len > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    while (pos < block_len) {
        unsigned char b = block[pos];
        char name_buf[UTILITY_H2_HPACK_NAME_MAX];
        char val_buf[UTILITY_H2_HPACK_VAL_MAX];
        const char *name_ptr = NULL;
        const char *val_ptr = NULL;
        size_t name_len = 0;
        size_t val_len = 0;
        utility_error_t rc;

        if (b & 0x80U) {
            /* Indexed Header Field (§6.1) */
            size_t idx = 0;
            rc = hpack_decode_int(block, block_len, &pos, 7U, &idx);
            if (rc != UTILITY_SUCCESS) return rc;
            rc = utility_hpack_lookup(ctx, idx, &name_ptr, &val_ptr);
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(name_ptr, val_ptr, cb_ctx) != 0) {
                return UTILITY_ERROR;
            }
        } else if ((b & 0xC0U) == 0x40U) {
            /* Literal Header Field with Incremental Indexing (§6.2.1) */
            size_t idx = 0;
            rc = hpack_decode_int(block, block_len, &pos, 6U, &idx);
            if (rc != UTILITY_SUCCESS) return rc;
            if (idx > 0) {
                rc = utility_hpack_lookup(ctx, idx, &name_ptr, NULL);
                if (rc != UTILITY_SUCCESS) return rc;
                name_len = strlen(name_ptr);
                if (name_len >= sizeof(name_buf)) return UTILITY_ERROR_BUFFER_OVERFLOW;
                memcpy(name_buf, name_ptr, name_len + 1U);
            } else {
                rc = hpack_decode_str(block, block_len, &pos, name_buf, sizeof(name_buf), &name_len);
                if (rc != UTILITY_SUCCESS) return rc;
            }
            rc = hpack_decode_str(block, block_len, &pos, val_buf, sizeof(val_buf), &val_len);
            if (rc != UTILITY_SUCCESS) return rc;

            rc = utility_hpack_dynamic_insert(ctx, name_buf, name_len, val_buf, val_len);
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(name_buf, val_buf, cb_ctx) != 0) {
                return UTILITY_ERROR;
            }
        } else if ((b & 0xE0U) == 0x20U) {
            /* Dynamic Table Size Update (§6.3) */
            size_t new_sz = 0;
            rc = hpack_decode_int(block, block_len, &pos, 5U, &new_sz);
            if (rc != UTILITY_SUCCESS) return rc;
            if (new_sz > ctx->hard_cap) {
                return UTILITY_ERR_PROTOCOL;
            }
            utility_hpack_set_max_size(ctx, new_sz);
        } else {
            /* Literal Header Field without Indexing (§6.2.2) or Never Indexed (§6.2.3) */
            size_t idx = 0;
            rc = hpack_decode_int(block, block_len, &pos, 4U, &idx);
            if (rc != UTILITY_SUCCESS) return rc;
            if (idx > 0) {
                rc = utility_hpack_lookup(ctx, idx, &name_ptr, NULL);
                if (rc != UTILITY_SUCCESS) return rc;
                name_len = strlen(name_ptr);
                if (name_len >= sizeof(name_buf)) return UTILITY_ERROR_BUFFER_OVERFLOW;
                memcpy(name_buf, name_ptr, name_len + 1U);
            } else {
                rc = hpack_decode_str(block, block_len, &pos, name_buf, sizeof(name_buf), &name_len);
                if (rc != UTILITY_SUCCESS) return rc;
            }
            rc = hpack_decode_str(block, block_len, &pos, val_buf, sizeof(val_buf), &val_len);
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(name_buf, val_buf, cb_ctx) != 0) {
                return UTILITY_ERROR;
            }
        }
    }

    return UTILITY_SUCCESS;
}

/* --- Full-Duplex Non-Blocking HTTP/2 Multiplexer --- */

#define H2_TX_MAX_CAP  (262144U)
#define H2_RX_MAX_CAP  (65536U)
#define H2_HDR_BLK_CAP (16384U)

typedef struct {
    int                    active;
    uint32_t               stream_id;
    size_t                 item_idx;
    utility_h2_req_item_t *item;
    int                    status_code;
    int                    has_content_length;
    uint64_t               content_length;
    uint64_t               bytes_received;
    int                    headers_done;
    int                    end_stream_rcvd;
    int                    sink_flushed;
    uint32_t               recv_window_consumed;
} h2_stream_t;

typedef struct {
    unsigned char *tx_buf;
    size_t         tx_cap;
    size_t         tx_off;
    size_t         tx_len;
    unsigned char *rx_buf;
    size_t         rx_cap;
    size_t         rx_len;
    unsigned char *hdr_blk;
    size_t         hdr_blk_len;
    uint32_t       hdr_blk_stream;
    int            hdr_blk_end_stream;
    int            awaiting_continuation;
    utility_hpack_t hpack_dec;
    uint32_t       peer_max_concurrent;
    uint32_t       peer_max_frame_size;
    int            got_peer_settings;
    int            goaway_rcvd;
    uint32_t       goaway_last_sid;
    uint32_t       conn_recv_consumed;
    uint32_t       next_stream_id;
    h2_stream_t    streams[UTILITY_H2_MAX_ACTIVE_STREAMS];
    uint32_t       active_count;
    uint32_t       peak_concurrent;
} h2_conn_t;

static utility_error_t h2_tx_append(h2_conn_t *c, const void *data, size_t len) {
    if (len == 0) {
        return UTILITY_SUCCESS;
    }
    if (c->tx_off > 0) {
        size_t rem = c->tx_len - c->tx_off;
        if (rem > 0) {
            memmove(c->tx_buf, c->tx_buf + c->tx_off, rem);
        }
        c->tx_off = 0;
        c->tx_len = rem;
    }
    if (c->tx_len + len > c->tx_cap) {
        size_t ncap = c->tx_cap ? c->tx_cap * 2U : 16384U;
        unsigned char *nbuf;
        while (ncap < c->tx_len + len) {
            ncap *= 2U;
        }
        if (ncap > H2_TX_MAX_CAP) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        nbuf = (unsigned char *)realloc(c->tx_buf, ncap);
        if (!nbuf) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        c->tx_buf = nbuf;
        c->tx_cap = ncap;
    }
    memcpy(c->tx_buf + c->tx_len, data, len);
    c->tx_len += len;
    return UTILITY_SUCCESS;
}

static utility_error_t h2_queue_frame(
    h2_conn_t *c,
    uint8_t type,
    uint8_t flags,
    uint32_t stream_id,
    const void *payload,
    uint32_t length
) {
    utility_h2_frame_hdr_t hdr;
    unsigned char raw[UTILITY_H2_FRAME_HDR_LEN];
    utility_error_t rc;

    hdr.length = length;
    hdr.type = type;
    hdr.flags = flags;
    hdr.stream_id = stream_id;
    utility_h2_encode_frame_hdr(raw, &hdr);

    rc = h2_tx_append(c, raw, sizeof(raw));
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (length > 0 && payload) {
        rc = h2_tx_append(c, payload, (size_t)length);
    }
    return rc;
}

static utility_error_t h2_queue_window_update(h2_conn_t *c, uint32_t stream_id, uint32_t inc) {
    unsigned char buf[4];
    inc &= 0x7FFFFFFFUL;
    if (inc == 0) {
        return UTILITY_SUCCESS;
    }
    buf[0] = (unsigned char)((inc >> 24) & 0x7FU);
    buf[1] = (unsigned char)((inc >> 16) & 0xFFU);
    buf[2] = (unsigned char)((inc >> 8) & 0xFFU);
    buf[3] = (unsigned char)(inc & 0xFFU);
    return h2_queue_frame(c, UTILITY_H2_FRAME_WINDOW_UPDATE, 0x00U, stream_id, buf, 4U);
}

static h2_stream_t *h2_find_stream(h2_conn_t *c, uint32_t sid) {
    size_t i;
    for (i = 0; i < UTILITY_H2_MAX_ACTIVE_STREAMS; i++) {
        if (c->streams[i].active && c->streams[i].stream_id == sid) {
            return &c->streams[i];
        }
    }
    return NULL;
}

static int h2_stream_is_redirect(const h2_stream_t *st) {
    if (!st || !st->item || st->item->location[0] == '\0') {
        return 0;
    }
    return (st->status_code == 301 || st->status_code == 302 ||
            st->status_code == 303 || st->status_code == 307 ||
            st->status_code == 308) ? 1 : 0;
}

static void h2_finish_stream(h2_conn_t *c, h2_stream_t *st, utility_error_t err) {
    if (!st || !st->active) {
        return;
    }
    if (err == UTILITY_SUCCESS && !st->sink_flushed && !h2_stream_is_redirect(st)) {
        st->sink_flushed = 1;
        if (st->item && st->item->req && st->item->req->body_sink) {
            utility_error_t frc = utility_sink_flush(
                st->item->req->body_sink,
                st->item->req->body_sink_ctx
            );
            if (frc != UTILITY_SUCCESS) {
                err = frc;
            }
        }
        if (st->item && st->item->req && st->item->req->progress_cb) {
            uint64_t tot = st->has_content_length ? st->content_length : st->bytes_received;
            st->item->req->progress_cb(st->bytes_received, tot, st->item->req->progress_ctx);
        }
    }
    if (st->item && st->item->resp) {
        st->item->resp->status_code = st->status_code;
        st->item->resp->negotiated_proto = UTILITY_PROTO_HTTP2;
        st->item->resp->content_length = st->has_content_length ? st->content_length : st->bytes_received;
        st->item->resp->bytes_received = st->bytes_received;
        st->item->resp->error = err;
    }
    st->active = 0;
    if (c->active_count > 0) {
        c->active_count--;
    }
}

static int h2_on_decoded_header(const char *name, const char *value, void *ctx) {
    h2_stream_t *st = (h2_stream_t *)ctx;
    if (!st || !name || !value) {
        return -1;
    }
    if (strcmp(name, ":status") == 0) {
        int code = 0;
        const char *p = value;
        while (*p >= '0' && *p <= '9') {
            code = code * 10 + (*p - '0');
            p++;
        }
        if (code >= 100 && code <= 599) {
            st->status_code = code;
        }
    } else if (utility_http_ascii_ieq(name, "content-length")) {
        uint64_t cl = 0;
        const char *p = value;
        int ok = (*p != '\0') ? 1 : 0;
        while (*p != '\0') {
            if (*p < '0' || *p > '9') {
                ok = 0;
                break;
            }
            cl = cl * 10U + (uint64_t)(*p - '0');
            p++;
        }
        if (ok) {
            st->has_content_length = 1;
            st->content_length = cl;
        }
    } else if (utility_http_ascii_ieq(name, "location")) {
        size_t l = strlen(value);
        if (st->item && l < sizeof(st->item->location)) {
            memcpy(st->item->location, value, l + 1U);
        }
    } else if (utility_http_ascii_ieq(name, "alt-svc")) {
        size_t l = strlen(value);
        if (st->item && l < sizeof(st->item->alt_svc)) {
            memcpy(st->item->alt_svc, value, l + 1U);
            st->item->has_alt_svc = 1;
        }
    }

    if (name[0] != ':' && st->item && st->item->req && st->item->req->header_cb) {
        if (st->item->req->header_cb(name, value, st->item->req->header_cb_ctx) != 0) {
            return -1;
        }
    }
    return 0;
}

static utility_error_t h2_open_stream(
    h2_conn_t *c,
    size_t item_idx,
    utility_h2_req_item_t *item
) {
    unsigned char hbuf[8192];
    size_t hlen = 0;
    size_t slot = UTILITY_H2_MAX_ACTIVE_STREAMS;
    size_t i;
    uint32_t sid;
    utility_error_t rc;

    for (i = 0; i < UTILITY_H2_MAX_ACTIVE_STREAMS; i++) {
        if (!c->streams[i].active) {
            slot = i;
            break;
        }
    }
    if (slot >= UTILITY_H2_MAX_ACTIVE_STREAMS) {
        return UTILITY_ERROR;
    }

    rc = utility_hpack_encode_request(
        item->method ? item->method : "GET",
        &item->url,
        item->req ? item->req->headers : NULL,
        item->req ? item->req->header_count : 0,
        item->strip_sensitive,
        item->req ? item->req->range_start : 0,
        hbuf,
        sizeof(hbuf),
        &hlen
    );
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    sid = c->next_stream_id;
    c->next_stream_id += 2U;

    memset(&c->streams[slot], 0, sizeof(c->streams[slot]));
    c->streams[slot].active = 1;
    c->streams[slot].stream_id = sid;
    c->streams[slot].item_idx = item_idx;
    c->streams[slot].item = item;
    item->assigned_stream_id = sid;

    c->active_count++;
    if (c->active_count > c->peak_concurrent) {
        c->peak_concurrent = c->active_count;
    }

    return h2_queue_frame(
        c,
        UTILITY_H2_FRAME_HEADERS,
        (uint8_t)(UTILITY_H2_FLAG_END_STREAM | UTILITY_H2_FLAG_END_HEADERS),
        sid,
        hbuf,
        (uint32_t)hlen
    );
}

static utility_error_t h2_process_frame(
    h2_conn_t *c,
    const utility_h2_frame_hdr_t *hdr,
    const unsigned char *payload
) {
    if (c->awaiting_continuation) {
        if (hdr->type != UTILITY_H2_FRAME_CONTINUATION || hdr->stream_id != c->hdr_blk_stream) {
            return UTILITY_ERR_PROTOCOL;
        }
        if (c->hdr_blk_len + (size_t)hdr->length > H2_HDR_BLK_CAP) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        if (hdr->length > 0) {
            memcpy(c->hdr_blk + c->hdr_blk_len, payload, (size_t)hdr->length);
            c->hdr_blk_len += (size_t)hdr->length;
        }
        if (hdr->flags & UTILITY_H2_FLAG_END_HEADERS) {
            h2_stream_t *st = h2_find_stream(c, c->hdr_blk_stream);
            c->awaiting_continuation = 0;
            if (st) {
                utility_error_t drc = utility_hpack_decode_block(
                    &c->hpack_dec, c->hdr_blk, c->hdr_blk_len, h2_on_decoded_header, st
                );
                if (drc != UTILITY_SUCCESS) {
                    return drc;
                }
                st->headers_done = 1;
                if (c->hdr_blk_end_stream) {
                    st->end_stream_rcvd = 1;
                    h2_finish_stream(c, st, UTILITY_SUCCESS);
                }
            }
            c->hdr_blk_len = 0;
        }
        return UTILITY_SUCCESS;
    }

    switch (hdr->type) {
        case UTILITY_H2_FRAME_SETTINGS: {
            if (hdr->stream_id != 0) {
                return UTILITY_ERR_PROTOCOL;
            }
            if (hdr->flags & UTILITY_H2_FLAG_ACK) {
                if (hdr->length != 0) {
                    return UTILITY_ERR_PROTOCOL;
                }
                return UTILITY_SUCCESS;
            }
            if ((hdr->length % 6U) != 0) {
                return UTILITY_ERR_PROTOCOL;
            }
            {
                uint32_t off;
                for (off = 0; off < hdr->length; off += 6U) {
                    uint16_t id = (uint16_t)(((uint16_t)payload[off] << 8) | payload[off + 1U]);
                    uint32_t val = ((uint32_t)payload[off + 2U] << 24) |
                                   ((uint32_t)payload[off + 3U] << 16) |
                                   ((uint32_t)payload[off + 4U] << 8) |
                                   (uint32_t)payload[off + 5U];
                    if (id == UTILITY_H2_SET_MAX_CONCURRENT_STREAMS) {
                        c->peer_max_concurrent = (val == 0) ? 1U : val;
                        if (c->peer_max_concurrent > UTILITY_H2_MAX_ACTIVE_STREAMS) {
                            c->peer_max_concurrent = UTILITY_H2_MAX_ACTIVE_STREAMS;
                        }
                    } else if (id == UTILITY_H2_SET_MAX_FRAME_SIZE && val >= 16384U && val <= 16777215U) {
                        c->peer_max_frame_size = val;
                    }
                }
            }
            c->got_peer_settings = 1;
            return h2_queue_frame(c, UTILITY_H2_FRAME_SETTINGS, UTILITY_H2_FLAG_ACK, 0, NULL, 0);
        }

        case UTILITY_H2_FRAME_PING: {
            if (hdr->stream_id != 0 || hdr->length != 8U) {
                return UTILITY_ERR_PROTOCOL;
            }
            if (!(hdr->flags & UTILITY_H2_FLAG_ACK)) {
                return h2_queue_frame(c, UTILITY_H2_FRAME_PING, UTILITY_H2_FLAG_ACK, 0, payload, 8U);
            }
            return UTILITY_SUCCESS;
        }

        case UTILITY_H2_FRAME_WINDOW_UPDATE: {
            if (hdr->length != 4U) {
                return UTILITY_ERR_PROTOCOL;
            }
            return UTILITY_SUCCESS;
        }

        case UTILITY_H2_FRAME_GOAWAY: {
            if (hdr->stream_id != 0 || hdr->length < 8U) {
                return UTILITY_ERR_PROTOCOL;
            }
            c->goaway_rcvd = 1;
            c->goaway_last_sid = (((uint32_t)(payload[0] & 0x7FU)) << 24) |
                                 ((uint32_t)payload[1] << 16) |
                                 ((uint32_t)payload[2] << 8) |
                                 (uint32_t)payload[3];
            {
                size_t i;
                for (i = 0; i < UTILITY_H2_MAX_ACTIVE_STREAMS; i++) {
                    if (c->streams[i].active && c->streams[i].stream_id > c->goaway_last_sid) {
                        h2_finish_stream(c, &c->streams[i], UTILITY_ERR_NET);
                    }
                }
            }
            return UTILITY_SUCCESS;
        }

        case UTILITY_H2_FRAME_RST_STREAM: {
            h2_stream_t *st;
            if (hdr->stream_id == 0 || hdr->length != 4U) {
                return UTILITY_ERR_PROTOCOL;
            }
            st = h2_find_stream(c, hdr->stream_id);
            if (st) {
                h2_finish_stream(c, st, UTILITY_ERR_NET);
            }
            return UTILITY_SUCCESS;
        }

        case UTILITY_H2_FRAME_HEADERS: {
            size_t off = 0;
            size_t pad_len = 0;
            size_t frag_len;
            h2_stream_t *st;

            if (hdr->stream_id == 0) {
                return UTILITY_ERR_PROTOCOL;
            }
            if (hdr->flags & UTILITY_H2_FLAG_PADDED) {
                if (hdr->length < 1U) return UTILITY_ERR_PROTOCOL;
                pad_len = (size_t)payload[off++];
            }
            if (hdr->flags & UTILITY_H2_FLAG_PRIORITY) {
                if (off + 5U > (size_t)hdr->length) return UTILITY_ERR_PROTOCOL;
                off += 5U;
            }
            if (off + pad_len > (size_t)hdr->length) {
                return UTILITY_ERR_PROTOCOL;
            }
            frag_len = (size_t)hdr->length - off - pad_len;

            if (hdr->flags & UTILITY_H2_FLAG_END_HEADERS) {
                st = h2_find_stream(c, hdr->stream_id);
                if (st) {
                    utility_error_t drc = utility_hpack_decode_block(
                        &c->hpack_dec, payload + off, frag_len, h2_on_decoded_header, st
                    );
                    if (drc != UTILITY_SUCCESS) {
                        return drc;
                    }
                    st->headers_done = 1;
                    if (hdr->flags & UTILITY_H2_FLAG_END_STREAM) {
                        st->end_stream_rcvd = 1;
                        h2_finish_stream(c, st, UTILITY_SUCCESS);
                    }
                }
            } else {
                if (frag_len > H2_HDR_BLK_CAP) {
                    return UTILITY_ERROR_BUFFER_OVERFLOW;
                }
                if (frag_len > 0) {
                    memcpy(c->hdr_blk, payload + off, frag_len);
                }
                c->hdr_blk_len = frag_len;
                c->hdr_blk_stream = hdr->stream_id;
                c->hdr_blk_end_stream = (hdr->flags & UTILITY_H2_FLAG_END_STREAM) ? 1 : 0;
                c->awaiting_continuation = 1;
            }
            return UTILITY_SUCCESS;
        }

        case UTILITY_H2_FRAME_DATA: {
            size_t off = 0;
            size_t pad_len = 0;
            size_t data_len;
            h2_stream_t *st;

            if (hdr->stream_id == 0) {
                return UTILITY_ERR_PROTOCOL;
            }
            if (hdr->flags & UTILITY_H2_FLAG_PADDED) {
                if (hdr->length < 1U) return UTILITY_ERR_PROTOCOL;
                pad_len = (size_t)payload[off++];
            }
            if (off + pad_len > (size_t)hdr->length) {
                return UTILITY_ERR_PROTOCOL;
            }
            data_len = (size_t)hdr->length - off - pad_len;

            /* Flow-control replenishment for connection */
            c->conn_recv_consumed += hdr->length;
            if (c->conn_recv_consumed >= 16384U) {
                utility_error_t wrc = h2_queue_window_update(c, 0, c->conn_recv_consumed);
                c->conn_recv_consumed = 0;
                if (wrc != UTILITY_SUCCESS) {
                    return wrc;
                }
            }

            st = h2_find_stream(c, hdr->stream_id);
            if (st) {
                if (data_len > 0) {
                    st->bytes_received += (uint64_t)data_len;
                    if (!h2_stream_is_redirect(st)) {
                        if (st->item && st->item->req && st->item->req->body_sink) {
                            long wrc = st->item->req->body_sink(
                                payload + off,
                                data_len,
                                st->item->req->body_sink_ctx
                            );
                            if (wrc < 0) {
                                h2_finish_stream(c, st, (utility_error_t)wrc);
                                return UTILITY_SUCCESS;
                            }
                        }
                        if (st->item && st->item->req && st->item->req->progress_cb) {
                            uint64_t tot = st->has_content_length ? st->content_length : 0;
                            st->item->req->progress_cb(
                                st->bytes_received,
                                tot,
                                st->item->req->progress_ctx
                            );
                        }
                    }
                }
                st->recv_window_consumed += hdr->length;
                if (!(hdr->flags & UTILITY_H2_FLAG_END_STREAM) && st->recv_window_consumed >= 16384U) {
                    utility_error_t wrc = h2_queue_window_update(c, st->stream_id, st->recv_window_consumed);
                    st->recv_window_consumed = 0;
                    if (wrc != UTILITY_SUCCESS) {
                        return wrc;
                    }
                }
                if (hdr->flags & UTILITY_H2_FLAG_END_STREAM) {
                    st->end_stream_rcvd = 1;
                    h2_finish_stream(c, st, UTILITY_SUCCESS);
                }
            }
            return UTILITY_SUCCESS;
        }

        default:
            /* Unknown or PRIORITY frames are cleanly ignored per RFC 9113 §4.1 */
            return UTILITY_SUCCESS;
    }
}

static long h2_io_read(utility_net_io_t *io, void *buf, size_t len, int *out_would_block) {
    ssize_t n;
    *out_would_block = 0;
    if (io->tls && io->tls->read) {
        return io->tls->read(io->tls_ctx, buf, len, out_would_block);
    }
    n = recv(io->fd, buf, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            *out_would_block = 1;
            return -1;
        }
        return -1;
    }
    return (long)n;
}

static long h2_io_write(utility_net_io_t *io, const void *buf, size_t len, int *out_would_block) {
    ssize_t n;
    *out_would_block = 0;
    if (io->tls && io->tls->write) {
        return io->tls->write(io->tls_ctx, buf, len, out_would_block);
    }
    n = send(io->fd, buf, len, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            *out_would_block = 1;
            return -1;
        }
        return -1;
    }
    return (long)n;
}

utility_error_t utility_h2_execute_batch(
    utility_net_io_t *io,
    utility_h2_req_item_t *items,
    size_t count,
    int io_timeout_ms,
    uint32_t *out_peak_concurrent
) {
    h2_conn_t conn;
    size_t next_item = 0;
    size_t completed = 0;
    utility_error_t fatal_err = UTILITY_SUCCESS;
    unsigned char init_settings[18];

    if (out_peak_concurrent) {
        *out_peak_concurrent = 0;
    }
    if (!io || io->fd < 0 || (!items && count > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (count == 0) {
        return UTILITY_SUCCESS;
    }
    if (io_timeout_ms <= 0) {
        io_timeout_ms = 30000;
    }

    memset(&conn, 0, sizeof(conn));
    conn.rx_buf = (unsigned char *)malloc(H2_RX_MAX_CAP);
    conn.hdr_blk = (unsigned char *)malloc(H2_HDR_BLK_CAP);
    if (!conn.rx_buf || !conn.hdr_blk) {
        free(conn.rx_buf);
        free(conn.hdr_blk);
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    conn.rx_cap = H2_RX_MAX_CAP;
    utility_hpack_init(&conn.hpack_dec, UTILITY_H2_HPACK_DEFAULT_MAX_TABLE);
    conn.peer_max_concurrent = UTILITY_H2_DEFAULT_MAX_CONCURRENT;
    conn.peer_max_frame_size = UTILITY_H2_DEFAULT_MAX_FRAME_SIZE;
    conn.next_stream_id = 1U;

    /* Queue 24-byte HTTP/2 client connection preface */
    fatal_err = h2_tx_append(&conn, UTILITY_H2_PREFACE, UTILITY_H2_PREFACE_LEN);

    /* Queue initial client SETTINGS (ENABLE_PUSH=0, MAX_CONCURRENT=16, INITIAL_WIN=65535) */
    if (fatal_err == UTILITY_SUCCESS) {
        /* ENABLE_PUSH = 0 */
        init_settings[0] = 0x00U; init_settings[1] = 0x02U;
        init_settings[2] = 0x00U; init_settings[3] = 0x00U;
        init_settings[4] = 0x00U; init_settings[5] = 0x00U;
        /* MAX_CONCURRENT_STREAMS = 16 */
        init_settings[6] = 0x00U; init_settings[7] = 0x03U;
        init_settings[8] = 0x00U; init_settings[9] = 0x00U;
        init_settings[10] = 0x00U; init_settings[11] = 0x10U;
        /* INITIAL_WINDOW_SIZE = 65535 */
        init_settings[12] = 0x00U; init_settings[13] = 0x04U;
        init_settings[14] = 0x00U; init_settings[15] = 0x00U;
        init_settings[16] = 0xFFU; init_settings[17] = 0xFFU;
        fatal_err = h2_queue_frame(&conn, UTILITY_H2_FRAME_SETTINGS, 0x00U, 0, init_settings, 18U);
    }

    /* Unified full-duplex non-blocking POLLIN | POLLOUT event loop */
    while (fatal_err == UTILITY_SUCCESS) {
        struct pollfd pfd;
        int prc;
        uint32_t eff_limit;

        /*
         * Guardrail 2: Wait for peer SETTINGS before opening >1 batch streams if
         * multiple items are queued, or respect peer_max_concurrent (capped at 16
         * until peer SETTINGS arrives). Wait at most until peer SETTINGS or if
         * count == 1 open immediately so single-shot requests don't stall an extra RTT.
         */
        eff_limit = conn.peer_max_concurrent;
        if (!conn.got_peer_settings && count > 1U) {
            /* Open at most 0 until peer SETTINGS arrives so peer's advertised
               SETTINGS_MAX_CONCURRENT_STREAMS is strictly honored from stream 1. */
            eff_limit = 0;
        }
        while (!conn.goaway_rcvd && next_item < count && conn.active_count < eff_limit) {
            utility_error_t orc = h2_open_stream(&conn, next_item, &items[next_item]);
            if (orc != UTILITY_SUCCESS) {
                if (items[next_item].resp) {
                    items[next_item].resp->error = orc;
                }
                completed++;
            }
            next_item++;
        }

        if ((next_item >= count || conn.goaway_rcvd) &&
            conn.active_count == 0 &&
            conn.tx_off >= conn.tx_len) {
            break;
        }

        pfd.fd = io->fd;
        pfd.events = POLLIN;
        if (conn.tx_off < conn.tx_len) {
            pfd.events |= POLLOUT;
        }
        pfd.revents = 0;

        do {
            prc = poll(&pfd, 1, io_timeout_ms);
        } while (prc < 0 && errno == EINTR);

        if (prc <= 0) {
            fatal_err = UTILITY_ERR_NET;
            break;
        }
        if (pfd.revents & (POLLERR | POLLNVAL)) {
            fatal_err = UTILITY_ERR_NET;
            break;
        }

        /* Non-blocking write drain (POLLOUT) */
        if ((pfd.revents & POLLOUT) && conn.tx_off < conn.tx_len) {
            while (conn.tx_off < conn.tx_len) {
                int wb = 0;
                long wn = h2_io_write(io, conn.tx_buf + conn.tx_off, conn.tx_len - conn.tx_off, &wb);
                if (wn > 0) {
                    conn.tx_off += (size_t)wn;
                } else if (wb) {
                    break;
                } else {
                    fatal_err = UTILITY_ERR_NET;
                    break;
                }
            }
            if (conn.tx_off >= conn.tx_len) {
                conn.tx_off = 0;
                conn.tx_len = 0;
            }
        }

        /* Non-blocking read & frame dispatch (POLLIN / POLLHUP) */
        if (fatal_err == UTILITY_SUCCESS && (pfd.revents & (POLLIN | POLLHUP))) {
            for (;;) {
                int wb = 0;
                long rn;
                if (conn.rx_len >= conn.rx_cap) {
                    fatal_err = UTILITY_ERROR_BUFFER_OVERFLOW;
                    break;
                }
                rn = h2_io_read(io, conn.rx_buf + conn.rx_len, conn.rx_cap - conn.rx_len, &wb);
                if (rn > 0) {
                    conn.rx_len += (size_t)rn;
                } else if (rn == 0) {
                    if (conn.active_count > 0 || (!conn.got_peer_settings && next_item < count)) {
                        fatal_err = UTILITY_ERR_TRUNCATED;
                    }
                    break;
                } else if (wb) {
                    break;
                } else {
                    fatal_err = UTILITY_ERR_NET;
                    break;
                }

                /* Parse all complete frames currently buffered in rx_buf */
                while (conn.rx_len >= UTILITY_H2_FRAME_HDR_LEN) {
                    utility_h2_frame_hdr_t fhdr;
                    size_t total_frame;
                    uint32_t before_active;

                    utility_h2_decode_frame_hdr(conn.rx_buf, &fhdr);
                    if (fhdr.length > conn.peer_max_frame_size && fhdr.length > 32768U) {
                        fatal_err = UTILITY_ERR_PROTOCOL;
                        break;
                    }
                    total_frame = UTILITY_H2_FRAME_HDR_LEN + (size_t)fhdr.length;
                    if (total_frame > conn.rx_cap) {
                        fatal_err = UTILITY_ERROR_BUFFER_OVERFLOW;
                        break;
                    }
                    if (conn.rx_len < total_frame) {
                        break;
                    }

                    before_active = conn.active_count;
                    fatal_err = h2_process_frame(&conn, &fhdr, conn.rx_buf + UTILITY_H2_FRAME_HDR_LEN);
                    if (conn.active_count < before_active) {
                        completed += (size_t)(before_active - conn.active_count);
                    }

                    if (conn.rx_len > total_frame) {
                        memmove(conn.rx_buf, conn.rx_buf + total_frame, conn.rx_len - total_frame);
                    }
                    conn.rx_len -= total_frame;

                    if (fatal_err != UTILITY_SUCCESS) {
                        break;
                    }
                }
                if (fatal_err != UTILITY_SUCCESS) {
                    break;
                }
            }
        }
    }

    /* Fail any remaining active or unstarted items cleanly */
    if (fatal_err != UTILITY_SUCCESS || conn.goaway_rcvd) {
        size_t i;
        utility_error_t rem_err = (fatal_err != UTILITY_SUCCESS) ? fatal_err : UTILITY_ERR_NET;
        for (i = 0; i < UTILITY_H2_MAX_ACTIVE_STREAMS; i++) {
            if (conn.streams[i].active) {
                h2_finish_stream(&conn, &conn.streams[i], rem_err);
            }
        }
        while (next_item < count) {
            if (items[next_item].resp) {
                items[next_item].resp->error = rem_err;
            }
            next_item++;
        }
    }

    if (fatal_err == UTILITY_SUCCESS) {
        size_t i;
        for (i = 0; i < count; i++) {
            if (items[i].resp && items[i].resp->error != UTILITY_SUCCESS) {
                fatal_err = items[i].resp->error;
                break;
            }
        }
    }

    if (out_peak_concurrent) {
        *out_peak_concurrent = conn.peak_concurrent;
    }

    free(conn.tx_buf);
    free(conn.rx_buf);
    free(conn.hdr_blk);
    (void)completed;
    return fatal_err;
}
