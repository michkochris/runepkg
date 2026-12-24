/******************************************************************************
- Filename:    utility_stream.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure C89 constant-memory push-sink streaming pipeline
               (zero external compression headers; pure internal GPLv3 codecs).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_STREAM_H
#define ARCH_UTILS_UTILITY_STREAM_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_matter.h"
#include "utility_digestion.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_STREAM_SCRATCH_SZ 16384
#define UTILITY_STREAM_LINE_MAX    4096

/*
 * Universal Layer 0 push-sink callback.
 *
 * Data call:  buf != NULL, len > 0
 *             Returns bytes consumed (>= 0) or negative utility_error_t.
 * EOF flush:  buf == NULL, len == 0
 *             Mandatory terminal call to flush decoders, finalize hashes,
 *             and verify stream completeness. Returns 0 (UTILITY_SUCCESS)
 *             or negative utility_error_t (e.g. UTILITY_ERR_TRUNCATED,
 *             UTILITY_ERR_CHECKSUM).
 */
typedef long (*utility_sink_fn)(const void *buf, size_t len, void *ctx);

/* Helper: invoke mandatory EOF flush on any sink. */
utility_error_t utility_sink_flush(utility_sink_fn sink, void *ctx);

/* --- 1. POSIX File Descriptor Sink --- */
typedef struct {
    int      fd;
    int      fsync_on_eof;
    int      flushed;
    int      last_errno;
    uint64_t bytes_written;
} utility_fd_sink_t;

void utility_fd_sink_init(utility_fd_sink_t *s, int fd, int fsync_on_eof);
long utility_fd_sink_write(const void *buf, size_t len, void *ctx);

/* --- 2. Stdout Sink --- */
long utility_stdout_sink_write(const void *buf, size_t len, void *ctx);

/* --- 3. Null Counting Sink --- */
typedef struct {
    uint64_t bytes_seen;
    int      flushed;
} utility_null_sink_t;

void utility_null_sink_init(utility_null_sink_t *s);
long utility_null_sink_write(const void *buf, size_t len, void *ctx);

/* --- 4. Bounded Memory Sink --- */
typedef struct {
    unsigned char *buf;
    size_t         cap;
    size_t         len;
    int            flushed;
} utility_mem_sink_t;

void utility_mem_sink_init(utility_mem_sink_t *s, void *buf, size_t cap);
long utility_mem_sink_write(const void *buf, size_t len, void *ctx);

/* --- 5. Pass-Through SHA-256 Digest Sink --- */
typedef struct {
    utility_sha256_ctx_t sha;
    utility_sink_fn      downstream;
    void                *downstream_ctx;
    unsigned char        digest[32];
    char                 hex[65];
    char                 expected_hex[65];
    int                  has_expected;
    int                  finalized;
    uint64_t             bytes_hashed;
} utility_sha256_sink_t;

void utility_sha256_sink_init(
    utility_sha256_sink_t *s,
    utility_sink_fn downstream,
    void *downstream_ctx,
    const char *expected_hex_or_null
);
long utility_sha256_sink_write(const void *buf, size_t len, void *ctx);

/* --- 6. Constant-Memory Decompression Sink (16 KB scratch buffer) --- */
typedef enum {
    UTILITY_CODEC_RAW  = 0,
    UTILITY_CODEC_GZIP = 1,
    UTILITY_CODEC_XZ   = 2,
    UTILITY_CODEC_ZSTD = 3
} utility_decomp_codec_t;

typedef struct {
    utility_decomp_codec_t codec;
    utility_sink_fn        downstream;
    void                  *downstream_ctx;
    uint64_t               max_out_bytes; /* 0 = unlimited */
    uint64_t               bytes_in;
    uint64_t               bytes_out;
    int                    initialized;
    int                    finished;
    int                    failed;
    unsigned char          scratch[UTILITY_STREAM_SCRATCH_SZ];

    /* Opaque internal codec state handles (Phases 2-4 clean-room GPLv3 engines) */
    void                  *codec_state;
} utility_decomp_sink_t;

int utility_decomp_codec_available(utility_decomp_codec_t codec);
utility_decomp_codec_t utility_decomp_codec_from_name(const char *filename);

utility_error_t utility_decomp_sink_init(
    utility_decomp_sink_t *s,
    utility_decomp_codec_t codec,
    utility_sink_fn downstream,
    void *downstream_ctx,
    uint64_t max_out_bytes
);
long utility_decomp_sink_write(const void *buf, size_t len, void *ctx);
void utility_decomp_sink_destroy(utility_decomp_sink_t *s);

/* --- 7. Constant-Memory Line Splitter Sink --- */
typedef int (*utility_line_cb_fn)(const char *line, size_t len, void *ctx);

typedef struct {
    utility_line_cb_fn cb;
    void              *cb_ctx;
    char               buf[UTILITY_STREAM_LINE_MAX];
    size_t             len;
    int                flushed;
    int                aborted;
    int                truncating;
} utility_line_sink_t;

void utility_line_sink_init(utility_line_sink_t *s, utility_line_cb_fn cb, void *cb_ctx);
long utility_line_sink_write(const void *buf, size_t len, void *ctx);

/* --- 8. Bridge from utility_matter.h pull stream to utility_sink_fn --- */
utility_error_t utility_stream_pump_to_sink(
    utility_stream_t *in_stream,
    utility_sink_fn sink,
    void *sink_ctx,
    uint64_t *out_bytes
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_STREAM_H */
