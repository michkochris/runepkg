/******************************************************************************
- Filename:    utility_zstd.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming ZSTD (RFC 8878) decoder,
               internal xxHash64 verifier, and spec-valid ZSTD frame packer
               (zero libzstd external dependency).
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_ZSTD_H
#define UTILITY_ZSTD_H

#include "utility_portable.h"
#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Hard OOM cap for ZSTD window allocations (bare-metal initramfs safe) */
#define UTILITY_ZSTD_MAX_WINDOW      (64UL * 1024UL * 1024UL)
#define UTILITY_ZSTD_MAX_BLOCK_SIZE  131072U
#define UTILITY_ZSTD_FSE_MAX_LOG     9U
#define UTILITY_ZSTD_HUF_MAX_LOG     11U

typedef enum {
    UTILITY_ZSTD_OK              =  0,
    UTILITY_ZSTD_STREAM_END      =  1,
    UTILITY_ZSTD_NEED_INPUT      =  2,
    UTILITY_ZSTD_OUT_FULL        =  3,
    UTILITY_ZSTD_ERR_INVAL       = -1,
    UTILITY_ZSTD_ERR_CORRUPT     = -2,
    UTILITY_ZSTD_ERR_CHECKSUM    = -3,
    UTILITY_ZSTD_ERR_TRUNCATED   = -4,
    UTILITY_ZSTD_ERR_UNSUPPORTED = -5,
    UTILITY_ZSTD_ERR_NOMEM       = -6
} utility_zstd_status_t;

/* Pure C89 streaming xxHash64 state (uses UTILITY_U64_C, zero ULL suffixes) */
typedef struct {
    uint64_t      total_len;
    uint64_t      v1;
    uint64_t      v2;
    uint64_t      v3;
    uint64_t      v4;
    unsigned char mem[32];
    size_t        memsize;
} utility_xxh64_t;

/* FSE decoding table entry (max 512 entries for log <= 9) */
typedef struct {
    unsigned char symbol;
    unsigned char nb_bits;
    uint16_t      base;
} utility_zstd_fse_entry_t;

typedef struct {
    utility_zstd_fse_entry_t entries[1U << UTILITY_ZSTD_FSE_MAX_LOG];
    unsigned int             log;
    int                      ready;
} utility_zstd_fse_table_t;

/* Huffman decoding table entry (max 2048 entries for max_bits <= 11) */
typedef struct {
    unsigned char symbol;
    unsigned char nb_bits;
} utility_zstd_huf_entry_t;

typedef struct {
    utility_zstd_huf_entry_t entries[1U << UTILITY_ZSTD_HUF_MAX_LOG];
    unsigned int             max_bits;
    int                      ready;
} utility_zstd_huf_table_t;

/* Streaming RFC 8878 ZSTD decoder state (heap-allocate for musl stack safety) */
typedef struct {
    int                      state;
    uint64_t                 max_window_bytes;

    /* Frame header / skippable frame parsing */
    unsigned char            hdr_buf[18];
    unsigned int             hdr_pos;
    unsigned int             hdr_need;
    uint64_t                 skip_rem;

    unsigned char            fhd;
    int                      single_segment;
    int                      has_checksum;
    int                      has_fcs;
    uint64_t                 fcs_expect;
    uint64_t                 frame_out_bytes;
    uint64_t                 window_size;
    size_t                   block_max_size;
    utility_xxh64_t          xxh;

    /* Current block state */
    unsigned char            bhdr[3];
    unsigned int             bhdr_pos;
    int                      last_block;
    unsigned int             blk_type;
    size_t                   blk_size;
    size_t                   blk_pos;
    unsigned char            rle_byte;

    /* Reusable heap buffers (lazily allocated, freed in destroy) */
    unsigned char           *comp_buf;     /* 128 KB compressed block input */
    unsigned char           *lit_buf;      /* 128 KB decoded literals */
    unsigned char           *out_blk_buf;  /* 128 KB decoded block output */
    size_t                   out_blk_len;
    size_t                   out_blk_rd;

    /* Sliding window ring buffer */
    unsigned char           *win_buf;
    size_t                   win_alloc;
    size_t                   win_size;
    size_t                   win_pos;
    uint64_t                 win_total;

    /* Per-frame persistent repeat state */
    uint32_t                 rep[3];
    utility_zstd_huf_table_t huf_tbl;
    utility_zstd_fse_table_t ll_tbl;
    utility_zstd_fse_table_t of_tbl;
    utility_zstd_fse_table_t ml_tbl;

    /* Frame trailing 4-byte checksum */
    unsigned char            chk_buf[4];
    unsigned int             chk_pos;
    int                      got_any_frame;
} utility_zstd_dec_t;

/* Streaming valid RFC 8878 ZSTD packer (Raw/RLE blocks + xxHash64 checksum) */
typedef struct {
    int             state;
    utility_xxh64_t xxh;
    unsigned char   in_buf[UTILITY_ZSTD_MAX_BLOCK_SIZE];
    size_t          in_len;
    unsigned char   out_buf[UTILITY_ZSTD_MAX_BLOCK_SIZE + 64U];
    size_t          out_rd;
    size_t          out_wr;
} utility_zstd_enc_t;

/* Pure C89 xxHash64 API */
void     utility_xxh64_init(utility_xxh64_t *s, uint64_t seed);
void     utility_xxh64_update(utility_xxh64_t *s, const unsigned char *data, size_t len);
uint64_t utility_xxh64_final(const utility_xxh64_t *s);

/* Streaming ZSTD Decoder API */
void utility_zstd_dec_init(utility_zstd_dec_t *s, uint64_t max_window_bytes);
void utility_zstd_dec_destroy(utility_zstd_dec_t *s);

utility_zstd_status_t utility_zstd_dec_step(
    utility_zstd_dec_t  *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
);

/* Streaming ZSTD Packer API */
void utility_zstd_enc_init(utility_zstd_enc_t *s);

utility_zstd_status_t utility_zstd_enc_step(
    utility_zstd_enc_t  *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
);

/* Convenience FD-to-FD wrappers (built strictly on the clean-room core) */
utility_error_t utility_zstd_decompress_fd(int fd_in, int fd_out);
utility_error_t utility_zstd_compress_fd(int fd_in, int fd_out, int compression_level);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_ZSTD_H */
