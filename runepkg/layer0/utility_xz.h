/******************************************************************************
- Filename:    utility_xz.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Clean-room GPLv3 ANSI C89 streaming XZ (.xz 1.0.4) container,
               LZMA2/LZMA range decoder, x86/ARM64 BCJ branch filters,
               CRC32/CRC64-ECMA/SHA-256 verification, and spec-valid .xz packer
               (zero liblzma external dependency).
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_XZ_H
#define ARCH_UTILS_UTILITY_XZ_H

#include "utility_portable.h"
#include "utility_digestion.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Hard OOM cap for dictionary allocations (safe for bare-metal initramfs) */
#define UTILITY_XZ_MAX_DICT_SIZE   (64UL * 1024UL * 1024UL)
#define UTILITY_XZ_CHUNK_BUF_SIZE  65536U
#define UTILITY_XZ_BCJ_BUF_SIZE    4096U
#define UTILITY_XZ_LIT_PROBS_MAX   (0x300U * 16U)

typedef enum {
    UTILITY_XZ_OK              =  0,
    UTILITY_XZ_STREAM_END      =  1,
    UTILITY_XZ_NEED_INPUT      =  2,
    UTILITY_XZ_OUT_FULL        =  3,
    UTILITY_XZ_ERR_INVAL       = -1,
    UTILITY_XZ_ERR_CORRUPT     = -2,
    UTILITY_XZ_ERR_CHECKSUM    = -3,
    UTILITY_XZ_ERR_TRUNCATED   = -4,
    UTILITY_XZ_ERR_UNSUPPORTED = -5,
    UTILITY_XZ_ERR_NOMEM       = -6
} utility_xz_status_t;

/* LZMA length probability model */
typedef struct {
    uint16_t choice;
    uint16_t choice2;
    uint16_t low[16][8];
    uint16_t mid[16][8];
    uint16_t high[256];
} utility_lzma_len_dec_t;

/* Streaming XZ / LZMA2 + BCJ decoder state */
typedef struct {
    int                   state;
    uint64_t              max_dict_bytes;

    /* Stream header / flags / index tracking */
    unsigned char         hdr_buf[12];
    unsigned int          hdr_pos;
    unsigned char         stream_flags[2];
    unsigned int          check_type;
    unsigned int          check_size;
    uint64_t              blocks_seen;
    utility_sha256_ctx_t  blk_index_hash;
    utility_sha256_ctx_t  idx_index_hash;

    /* Current block header & size accounting */
    unsigned char         bhdr_buf[1024];
    unsigned int          bhdr_size;
    unsigned int          bhdr_pos;
    int                   has_comp_size;
    int                   has_uncomp_size;
    uint64_t              expect_comp_size;
    uint64_t              expect_uncomp_size;
    uint64_t              blk_comp_bytes;
    uint64_t              blk_uncomp_bytes;
    unsigned int          pad_rem;

    /* Active block check state */
    uint32_t              chk_crc32;
    uint64_t              chk_crc64;
    utility_sha256_ctx_t  chk_sha256;
    unsigned char         chk_buf[32];
    unsigned int          chk_pos;

    /* Optional BCJ filter (0 = none, 0x04 = x86, 0x0A = ARM64) */
    unsigned int          bcj_type;
    uint32_t              bcj_pos;
    uint32_t              bcj_x86_mask;
    unsigned char         bcj_buf[UTILITY_XZ_BCJ_BUF_SIZE];
    size_t                bcj_len;
    size_t                bcj_ready;
    size_t                bcj_rd;
    int                   bcj_flushed;

    /* LZMA2 chunk state */
    unsigned char         lz2_ctrl;
    unsigned char         lz2_hdr[6];
    unsigned int          lz2_hdr_need;
    unsigned int          lz2_hdr_pos;
    uint32_t              lz2_uncomp_rem;
    uint32_t              lz2_comp_size;
    uint32_t              lz2_comp_pos;
    int                   lz2_need_dict_reset;
    int                   lz2_need_props;
    unsigned char         chunk_buf[UTILITY_XZ_CHUNK_BUF_SIZE];

    /* LZMA range decoder & probability models */
    uint32_t              rc_range;
    uint32_t              rc_code;
    size_t                rc_pos;
    size_t                rc_end;
    unsigned int          lc;
    unsigned int          lp;
    unsigned int          pb;
    unsigned int          lzma_state;
    uint32_t              rep0;
    uint32_t              rep1;
    uint32_t              rep2;
    uint32_t              rep3;
    uint32_t              pending_match_len;
    uint32_t              pending_match_dist;

    uint16_t              is_match[12][16];
    uint16_t              is_rep[12];
    uint16_t              is_rep_g0[12];
    uint16_t              is_rep_g1[12];
    uint16_t              is_rep_g2[12];
    uint16_t              is_rep0_long[12][16];
    uint16_t              pos_slot[4][64];
    uint16_t              pos_special[115];
    uint16_t              pos_align[16];
    utility_lzma_len_dec_t len_dec;
    utility_lzma_len_dec_t rep_len_dec;
    uint16_t              lit_probs[UTILITY_XZ_LIT_PROBS_MAX];

    /* LZMA sliding dictionary ring buffer */
    unsigned char        *dict;
    uint32_t              dict_size;
    uint32_t              dict_alloc;
    uint32_t              dict_pos;
    uint64_t              dict_total;
    int                   dict_full;

    /* Index & Footer parsing state */
    uint32_t              idx_crc32;
    uint64_t              idx_bytes;
    uint64_t              idx_records_expect;
    uint64_t              idx_records_seen;
    uint64_t              idx_cur_unpadded;
    uint64_t              idx_cur_uncomp;
    uint64_t              vli_val;
    unsigned int          vli_shift;
    unsigned int          vli_bytes;
    int                   idx_sub;
    unsigned int          stream_pad_count;
} utility_xz_dec_t;

/* Streaming valid .xz container packer (LZMA2 uncompressed chunks + CRC64) */
typedef struct {
    int            state;
    uint64_t       comp_bytes;
    uint64_t       uncomp_bytes;
    uint64_t       crc64;
    int            first_chunk;
    unsigned char  in_buf[UTILITY_XZ_CHUNK_BUF_SIZE];
    size_t         in_len;
    unsigned char  out_buf[UTILITY_XZ_CHUNK_BUF_SIZE + 256U];
    size_t         out_rd;
    size_t         out_wr;
} utility_xz_enc_t;

/* Pure C89 CRC-64-ECMA (ECMA-182, uses UTILITY_U64_C, zero ULL suffixes) */
uint64_t utility_crc64_ecma_update(uint64_t crc, const unsigned char *data, size_t len);

/* Streaming XZ Decoder API */
void utility_xz_dec_init(utility_xz_dec_t *s, uint64_t max_dict_bytes);
void utility_xz_dec_destroy(utility_xz_dec_t *s);

utility_xz_status_t utility_xz_dec_step(
    utility_xz_dec_t    *s,
    const unsigned char *in_buf,
    size_t               in_len,
    size_t              *in_consumed,
    unsigned char       *out_buf,
    size_t               out_cap,
    size_t              *out_produced,
    int                  finish
);

/* Streaming XZ Packer API */
void utility_xz_enc_init(utility_xz_enc_t *s);

utility_xz_status_t utility_xz_enc_step(
    utility_xz_enc_t    *s,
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

#endif /* ARCH_UTILS_UTILITY_XZ_H */
