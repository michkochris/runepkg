/******************************************************************************
- Filename:    utility_deflate.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming GZIP / DEFLATE (RFC 1951 &
               RFC 1952) inflate and deflate state machines (zero zlib deps).
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_DEFLATE_H
#define ARCH_UTILS_UTILITY_DEFLATE_H

#include "utility_portable.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_DEFLATE_WIN_SIZE   32768U
#define UTILITY_DEFLATE_WIN_MASK   (UTILITY_DEFLATE_WIN_SIZE - 1U)
#define UTILITY_DEFLATE_HASH_BITS  12U
#define UTILITY_DEFLATE_HASH_SIZE  (1U << UTILITY_DEFLATE_HASH_BITS)
#define UTILITY_DEFLATE_HASH_MASK  (UTILITY_DEFLATE_HASH_SIZE - 1U)
#define UTILITY_DEFLATE_MAX_BITS   15U
#define UTILITY_DEFLATE_OUT_BUF_SZ 16384U

typedef enum {
    UTILITY_DEFLATE_MODE_RAW  = 0,
    UTILITY_DEFLATE_MODE_GZIP = 1
} utility_deflate_mode_t;

typedef enum {
    UTILITY_DEFLATE_OK            =  0,
    UTILITY_DEFLATE_STREAM_END    =  1,
    UTILITY_DEFLATE_NEED_INPUT    =  2,
    UTILITY_DEFLATE_OUT_FULL      =  3,
    UTILITY_DEFLATE_ERR_INVAL     = -1,
    UTILITY_DEFLATE_ERR_CORRUPT   = -2,
    UTILITY_DEFLATE_ERR_CHECKSUM  = -3,
    UTILITY_DEFLATE_ERR_TRUNCATED = -4
} utility_deflate_status_t;

/* Canonical Huffman table (1..15 bit codes, constant memory, zero over-read) */
typedef struct {
    unsigned short count[UTILITY_DEFLATE_MAX_BITS + 1U];
    unsigned short first_code[UTILITY_DEFLATE_MAX_BITS + 1U];
    unsigned short first_sym[UTILITY_DEFLATE_MAX_BITS + 1U];
    unsigned short symbols[288];
    unsigned int   max_bits;
    unsigned int   num_syms;
} utility_huff_table_t;

/* Streaming RFC 1951 / RFC 1952 Inflate state machine */
typedef struct {
    utility_deflate_mode_t mode;
    int                    state;
    int                    bfinal;

    /* LSB-first bit reader (pulls 1 byte at a time; never over-reads trailer) */
    uint32_t               bit_buf;
    unsigned int           bit_cnt;

    /* GZIP framing state */
    unsigned char          hdr_buf[10];
    unsigned int           hdr_pos;
    unsigned char          gz_flags;
    unsigned int           gz_xlen;
    unsigned int           tmp_pos;
    unsigned char          tmp_buf[8];
    uint32_t               crc32;
    uint32_t               isize;

    /* Stored block remaining bytes */
    unsigned int           stored_rem;

    /* Dynamic Huffman header decode state */
    unsigned int           hlit;
    unsigned int           hdist;
    unsigned int           hclen;
    unsigned int           dyn_idx;
    unsigned char          cl_lens[19];
    unsigned char          code_lens[288 + 32];
    unsigned int           rep_sym;
    unsigned int           rep_extra_bits;
    unsigned int           rep_base;

    /* Incremental bit-by-bit Huffman decode cursor */
    unsigned int           huff_code;
    unsigned int           huff_len;

    /* Match decode & copy cursor (pauses cleanly on 1-byte output buffer) */
    unsigned int           cur_len_sym;
    unsigned int           cur_len_extra_bits;
    unsigned int           match_len;
    unsigned int           cur_dist_sym;
    unsigned int           cur_dist_extra_bits;
    unsigned int           match_dist;

    /* Active Huffman tables */
    utility_huff_table_t   cl_tab;
    utility_huff_table_t   lit_tab;
    utility_huff_table_t   dist_tab;

    /* 32 KB sliding window */
    unsigned char          window[UTILITY_DEFLATE_WIN_SIZE];
    unsigned int           win_pos;
    uint32_t               win_filled;
} utility_inflate_t;

/* Streaming RFC 1951 / RFC 1952 Deflate state machine (LZ77 + Fixed/Stored) */
typedef struct {
    utility_deflate_mode_t mode;
    int                    state;
    int                    header_emitted;
    int                    trailer_emitted;

    /* Output bit accumulator */
    uint32_t               bit_buf;
    unsigned int           bit_cnt;

    /* Incremental GZIP CRC32 + ISIZE */
    uint32_t               crc32;
    uint32_t               isize;

    /* 64 KB sliding input buffer: [0..32767] history, [32768..65535] pending */
    unsigned char          in_win[UTILITY_DEFLATE_WIN_SIZE * 2U];
    unsigned int           hist_len;
    unsigned int           pend_len;

    /* Hash chains for LZ77 matching (indices into in_win) */
    int                    head[UTILITY_DEFLATE_HASH_SIZE];
    int                    prev[UTILITY_DEFLATE_WIN_SIZE * 2U];

    /* Staged compressed output ring (flushed incrementally to caller buffer) */
    unsigned char          out_buf[UTILITY_DEFLATE_OUT_BUF_SZ];
    size_t                 out_rd;
    size_t                 out_wr;
} utility_deflate_t;

/* Shared IEEE 802.3 CRC-32 (table-driven, pure C89) */
uint32_t utility_crc32_update(uint32_t crc, const unsigned char *data, size_t len);

/* Streaming Inflate API */
void utility_inflate_init(utility_inflate_t *s, utility_deflate_mode_t mode);

utility_deflate_status_t utility_inflate_step(
    utility_inflate_t   *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
);

/* Streaming Deflate API */
void utility_deflate_init(utility_deflate_t *s, utility_deflate_mode_t mode);

utility_deflate_status_t utility_deflate_step(
    utility_deflate_t   *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_DEFLATE_H */
