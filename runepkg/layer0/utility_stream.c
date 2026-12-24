/******************************************************************************
- Filename:    utility_stream.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure C89 constant-memory push-sink streaming pipeline
               (zero external compression dependencies).
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_stream.h"
#include "utility_deflate.h"
#include "utility_xz.h"
#include "utility_zstd.h"
#include <ctype.h>

static int stream_hex_eq_ct(const char *a, const char *b) {
    size_t i;
    unsigned char diff = 0;

    if (!a || !b) {
        return 0;
    }
    for (i = 0; i < 64; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (a[i] == '\0' || b[i] == '\0') {
            return 0;
        }
        diff |= (unsigned char)(ca ^ cb);
    }
    if (a[64] != '\0' || b[64] != '\0') {
        return 0;
    }
    return (diff == 0) ? 1 : 0;
}

static long stream_write_all_fd(int fd, const unsigned char *p, size_t len, int *out_errno) {
    size_t done = 0;

    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (out_errno) {
                *out_errno = errno;
            }
            return (long)UTILITY_ERROR;
        }
        if (n == 0) {
            if (out_errno) {
                *out_errno = EIO;
            }
            return (long)UTILITY_ERROR;
        }
        done += (size_t)n;
    }
    return (long)done;
}

utility_error_t utility_sink_flush(utility_sink_fn sink, void *ctx) {
    long rc;

    if (!sink) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = sink(NULL, 0, ctx);
    if (rc < 0) {
        return (utility_error_t)rc;
    }
    return UTILITY_SUCCESS;
}

/* --- 1. POSIX File Descriptor Sink --- */

void utility_fd_sink_init(utility_fd_sink_t *s, int fd, int fsync_on_eof) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->fd = fd;
    s->fsync_on_eof = fsync_on_eof ? 1 : 0;
}

long utility_fd_sink_write(const void *buf, size_t len, void *ctx) {
    utility_fd_sink_t *s = (utility_fd_sink_t *)ctx;
    long n;

    if (!s || s->fd < 0) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (buf == NULL && len == 0) {
        s->flushed = 1;
        if (s->fsync_on_eof) {
            if (fsync(s->fd) != 0 && errno != EINVAL && errno != EROFS) {
                s->last_errno = errno;
                return (long)UTILITY_ERROR;
            }
        }
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (len == 0) {
        return 0;
    }
    n = stream_write_all_fd(s->fd, (const unsigned char *)buf, len, &s->last_errno);
    if (n < 0) {
        return n;
    }
    s->bytes_written += (uint64_t)n;
    return n;
}

/* --- 2. Stdout Sink --- */

long utility_stdout_sink_write(const void *buf, size_t len, void *ctx) {
    (void)ctx;
    if (buf == NULL && len == 0) {
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (len == 0) {
        return 0;
    }
    return stream_write_all_fd(STDOUT_FILENO, (const unsigned char *)buf, len, NULL);
}

/* --- 3. Null Counting Sink --- */

void utility_null_sink_init(utility_null_sink_t *s) {
    if (!s) {
        return;
    }
    s->bytes_seen = 0;
    s->flushed = 0;
}

long utility_null_sink_write(const void *buf, size_t len, void *ctx) {
    utility_null_sink_t *s = (utility_null_sink_t *)ctx;
    if (!s) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (buf == NULL && len == 0) {
        s->flushed = 1;
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    s->bytes_seen += (uint64_t)len;
    return (long)len;
}

/* --- 4. Bounded Memory Sink --- */

void utility_mem_sink_init(utility_mem_sink_t *s, void *buf, size_t cap) {
    if (!s) {
        return;
    }
    s->buf = (unsigned char *)buf;
    s->cap = cap;
    s->len = 0;
    s->flushed = 0;
}

long utility_mem_sink_write(const void *buf, size_t len, void *ctx) {
    utility_mem_sink_t *s = (utility_mem_sink_t *)ctx;
    if (!s) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (buf == NULL && len == 0) {
        s->flushed = 1;
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL || (!s->buf && len > 0)) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (len > s->cap - s->len) {
        return (long)UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    if (len > 0) {
        memcpy(s->buf + s->len, buf, len);
        s->len += len;
    }
    return (long)len;
}

/* --- 5. Pass-Through SHA-256 Digest Sink --- */

void utility_sha256_sink_init(
    utility_sha256_sink_t *s,
    utility_sink_fn downstream,
    void *downstream_ctx,
    const char *expected_hex_or_null
) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    utility_sha256_init(&s->sha);
    s->downstream = downstream;
    s->downstream_ctx = downstream_ctx;
    if (expected_hex_or_null && expected_hex_or_null[0] != '\0') {
        size_t n = strlen(expected_hex_or_null);
        if (n == 64) {
            memcpy(s->expected_hex, expected_hex_or_null, 65);
            s->has_expected = 1;
        }
    }
}

long utility_sha256_sink_write(const void *buf, size_t len, void *ctx) {
    utility_sha256_sink_t *s = (utility_sha256_sink_t *)ctx;

    if (!s) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (buf == NULL && len == 0) {
        if (!s->finalized) {
            utility_sha256_final(&s->sha, s->digest);
            utility_digest_to_hex(s->digest, 32, s->hex);
            s->finalized = 1;
        }
        if (s->has_expected && !stream_hex_eq_ct(s->hex, s->expected_hex)) {
            return (long)UTILITY_ERR_CHECKSUM;
        }
        if (s->downstream) {
            long drc = s->downstream(NULL, 0, s->downstream_ctx);
            if (drc < 0) {
                return drc;
            }
        }
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (s->finalized) {
        return (long)UTILITY_ERROR_INVALID_INPUT;
    }
    if (len > 0) {
        utility_sha256_update(&s->sha, (const unsigned char *)buf, len);
        s->bytes_hashed += (uint64_t)len;
        if (s->downstream) {
            long drc = s->downstream(buf, len, s->downstream_ctx);
            if (drc < 0) {
                return drc;
            }
        }
    }
    return (long)len;
}

/* --- 6. Constant-Memory Decompression Sink (Pure Internal GPLv3 Codecs) --- */

static long decomp_emit_downstream(utility_decomp_sink_t *s, const void *buf, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (s->max_out_bytes > 0) {
        if ((uint64_t)len > s->max_out_bytes || s->bytes_out > s->max_out_bytes - (uint64_t)len) {
            s->failed = 1;
            return (long)UTILITY_ERROR_SIZE_LIMIT;
        }
    }
    if (s->downstream) {
        long rc = s->downstream(buf, len, s->downstream_ctx);
        if (rc < 0) {
            s->failed = 1;
            return rc;
        }
    }
    s->bytes_out += (uint64_t)len;
    return (long)len;
}

static utility_error_t deflate_status_to_err(utility_deflate_status_t st) {
    switch (st) {
        case UTILITY_DEFLATE_OK:
        case UTILITY_DEFLATE_STREAM_END:
        case UTILITY_DEFLATE_NEED_INPUT:
        case UTILITY_DEFLATE_OUT_FULL:
            return UTILITY_SUCCESS;
        case UTILITY_DEFLATE_ERR_CHECKSUM:
            return UTILITY_ERR_CHECKSUM;
        case UTILITY_DEFLATE_ERR_TRUNCATED:
            return UTILITY_ERR_TRUNCATED;
        case UTILITY_DEFLATE_ERR_INVAL:
            return UTILITY_ERROR_INVALID_INPUT;
        default:
            return UTILITY_ERR_PROTOCOL;
    }
}

static long gz_sink_pump(
    utility_decomp_sink_t *s,
    const unsigned char   *in_buf,
    size_t                 in_len,
    int                    finish
) {
    utility_inflate_t *inf = (utility_inflate_t *)s->codec_state;
    size_t off = 0U;

    if (!inf) {
        s->failed = 1;
        return (long)UTILITY_ERROR_NULL_POINTER;
    }

    for (;;) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_deflate_status_t st = utility_inflate_step(
            inf,
            in_buf ? (in_buf + off) : NULL,
            in_len - off,
            &in_used,
            s->scratch,
            UTILITY_STREAM_SCRATCH_SZ,
            &out_used,
            finish
        );

        off += in_used;

        if (out_used > 0U) {
            long drc = decomp_emit_downstream(s, s->scratch, out_used);
            if (drc < 0) {
                return drc;
            }
        }

        if (st == UTILITY_DEFLATE_STREAM_END) {
            s->finished = 1;
            return finish ? (long)UTILITY_SUCCESS : (long)in_len;
        }
        if (st == UTILITY_DEFLATE_NEED_INPUT) {
            if (!finish && off >= in_len) {
                return (long)in_len;
            }
            if (finish) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
            continue;
        }
        if (st == UTILITY_DEFLATE_OUT_FULL || st == UTILITY_DEFLATE_OK) {
            continue;
        }

        s->failed = 1;
        return (long)deflate_status_to_err(st);
    }
}

static utility_error_t xz_status_to_err(utility_xz_status_t st) {
    switch (st) {
        case UTILITY_XZ_OK:
        case UTILITY_XZ_STREAM_END:
        case UTILITY_XZ_NEED_INPUT:
        case UTILITY_XZ_OUT_FULL:
            return UTILITY_SUCCESS;
        case UTILITY_XZ_ERR_CHECKSUM:
            return UTILITY_ERR_CHECKSUM;
        case UTILITY_XZ_ERR_TRUNCATED:
            return UTILITY_ERR_TRUNCATED;
        case UTILITY_XZ_ERR_NOMEM:
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        case UTILITY_XZ_ERR_INVAL:
            return UTILITY_ERROR_INVALID_INPUT;
        default:
            return UTILITY_ERR_PROTOCOL;
    }
}

static long xz_sink_pump(
    utility_decomp_sink_t *s,
    const unsigned char   *in_buf,
    size_t                 in_len,
    int                    finish
) {
    utility_xz_dec_t *xzd = (utility_xz_dec_t *)s->codec_state;
    size_t off = 0U;

    if (!xzd) {
        s->failed = 1;
        return (long)UTILITY_ERROR_NULL_POINTER;
    }

    for (;;) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_xz_status_t st = utility_xz_dec_step(
            xzd,
            in_buf ? (in_buf + off) : NULL,
            in_len - off,
            &in_used,
            s->scratch,
            UTILITY_STREAM_SCRATCH_SZ,
            &out_used,
            finish
        );

        off += in_used;

        if (out_used > 0U) {
            long drc = decomp_emit_downstream(s, s->scratch, out_used);
            if (drc < 0) {
                return drc;
            }
        }

        if (st == UTILITY_XZ_STREAM_END) {
            s->finished = 1;
            return finish ? (long)UTILITY_SUCCESS : (long)in_len;
        }
        if (st == UTILITY_XZ_NEED_INPUT) {
            if (!finish && off >= in_len) {
                return (long)in_len;
            }
            if (finish) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
            continue;
        }
        if (st == UTILITY_XZ_OUT_FULL || st == UTILITY_XZ_OK) {
            continue;
        }

        s->failed = 1;
        return (long)xz_status_to_err(st);
    }
}

static utility_error_t zstd_status_to_err(utility_zstd_status_t st) {
    switch (st) {
        case UTILITY_ZSTD_OK:
        case UTILITY_ZSTD_STREAM_END:
        case UTILITY_ZSTD_NEED_INPUT:
        case UTILITY_ZSTD_OUT_FULL:
            return UTILITY_SUCCESS;
        case UTILITY_ZSTD_ERR_CHECKSUM:
            return UTILITY_ERR_CHECKSUM;
        case UTILITY_ZSTD_ERR_TRUNCATED:
            return UTILITY_ERR_TRUNCATED;
        case UTILITY_ZSTD_ERR_NOMEM:
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        case UTILITY_ZSTD_ERR_INVAL:
            return UTILITY_ERROR_INVALID_INPUT;
        default:
            return UTILITY_ERR_PROTOCOL;
    }
}

static long zstd_sink_pump(
    utility_decomp_sink_t *s,
    const unsigned char   *in_buf,
    size_t                 in_len,
    int                    finish
) {
    utility_zstd_dec_t *zd = (utility_zstd_dec_t *)s->codec_state;
    size_t off = 0U;

    if (!zd) {
        s->failed = 1;
        return (long)UTILITY_ERROR_NULL_POINTER;
    }

    for (;;) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_zstd_status_t st = utility_zstd_dec_step(
            zd,
            in_buf ? (in_buf + off) : NULL,
            in_len - off,
            &in_used,
            s->scratch,
            UTILITY_STREAM_SCRATCH_SZ,
            &out_used,
            finish
        );

        off += in_used;

        if (out_used > 0U) {
            long drc = decomp_emit_downstream(s, s->scratch, out_used);
            if (drc < 0) {
                return drc;
            }
        }

        if (st == UTILITY_ZSTD_STREAM_END) {
            s->finished = 1;
            return finish ? (long)UTILITY_SUCCESS : (long)in_len;
        }
        if (st == UTILITY_ZSTD_NEED_INPUT) {
            if (!finish && off >= in_len) {
                return (long)in_len;
            }
            if (finish) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
            continue;
        }
        if (st == UTILITY_ZSTD_OUT_FULL || st == UTILITY_ZSTD_OK) {
            continue;
        }

        s->failed = 1;
        return (long)zstd_status_to_err(st);
    }
}

int utility_decomp_codec_available(utility_decomp_codec_t codec) {
    switch (codec) {
        case UTILITY_CODEC_RAW:
        case UTILITY_CODEC_GZIP:
        case UTILITY_CODEC_XZ:
        case UTILITY_CODEC_ZSTD:
            return 1;
        default:
            return 0;
    }
}

utility_decomp_codec_t utility_decomp_codec_from_name(const char *filename) {
    size_t n;
    if (!filename) {
        return UTILITY_CODEC_RAW;
    }
    n = strlen(filename);
    if (n >= 3U && strcmp(filename + n - 3U, ".gz") == 0) {
        return UTILITY_CODEC_GZIP;
    }
    if (n >= 3U && strcmp(filename + n - 3U, ".xz") == 0) {
        return UTILITY_CODEC_XZ;
    }
    if (n >= 4U && strcmp(filename + n - 4U, ".zst") == 0) {
        return UTILITY_CODEC_ZSTD;
    }
    return UTILITY_CODEC_RAW;
}

utility_error_t utility_decomp_sink_init(
    utility_decomp_sink_t *s,
    utility_decomp_codec_t codec,
    utility_sink_fn downstream,
    void *downstream_ctx,
    uint64_t max_out_bytes
) {
    if (!s) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(s, 0, sizeof(*s));
    s->codec = codec;
    s->downstream = downstream;
    s->downstream_ctx = downstream_ctx;
    s->max_out_bytes = max_out_bytes;

    switch (codec) {
        case UTILITY_CODEC_RAW:
            s->initialized = 1;
            return UTILITY_SUCCESS;

        case UTILITY_CODEC_GZIP: {
            utility_inflate_t *inf = (utility_inflate_t *)malloc(sizeof(*inf));
            if (!inf) {
                return UTILITY_ERROR_MEMORY_ALLOCATION;
            }
            utility_inflate_init(inf, UTILITY_DEFLATE_MODE_GZIP);
            s->codec_state = inf;
            s->initialized = 1;
            return UTILITY_SUCCESS;
        }

        case UTILITY_CODEC_XZ: {
            utility_xz_dec_t *xzd = (utility_xz_dec_t *)malloc(sizeof(*xzd));
            if (!xzd) {
                return UTILITY_ERROR_MEMORY_ALLOCATION;
            }
            utility_xz_dec_init(xzd, UTILITY_XZ_MAX_DICT_SIZE);
            s->codec_state = xzd;
            s->initialized = 1;
            return UTILITY_SUCCESS;
        }

        case UTILITY_CODEC_ZSTD: {
            utility_zstd_dec_t *zd = (utility_zstd_dec_t *)malloc(sizeof(*zd));
            if (!zd) {
                return UTILITY_ERROR_MEMORY_ALLOCATION;
            }
            utility_zstd_dec_init(zd, UTILITY_ZSTD_MAX_WINDOW);
            s->codec_state = zd;
            s->initialized = 1;
            return UTILITY_SUCCESS;
        }

        default:
            return UTILITY_ERROR_INVALID_INPUT;
    }
}

long utility_decomp_sink_write(const void *buf, size_t len, void *ctx) {
    utility_decomp_sink_t *s = (utility_decomp_sink_t *)ctx;

    if (!s || !s->initialized) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (s->failed) {
        return (long)UTILITY_ERROR;
    }

    /* Mandatory EOF flush path */
    if (buf == NULL && len == 0U) {
        if (s->codec == UTILITY_CODEC_RAW) {
            s->finished = 1;
        } else if (s->codec == UTILITY_CODEC_GZIP) {
            long grc = gz_sink_pump(s, NULL, 0U, 1);
            if (grc < 0) {
                return grc;
            }
            if (!s->finished) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
        } else if (s->codec == UTILITY_CODEC_XZ) {
            long xrc = xz_sink_pump(s, NULL, 0U, 1);
            if (xrc < 0) {
                return xrc;
            }
            if (!s->finished) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
        } else if (s->codec == UTILITY_CODEC_ZSTD) {
            long zrc = zstd_sink_pump(s, NULL, 0U, 1);
            if (zrc < 0) {
                return zrc;
            }
            if (!s->finished) {
                s->failed = 1;
                return (long)UTILITY_ERR_TRUNCATED;
            }
        } else {
            return (long)UTILITY_ERR_NOT_IMPLEMENTED;
        }

        if (s->downstream) {
            long drc = s->downstream(NULL, 0U, s->downstream_ctx);
            if (drc < 0) {
                s->failed = 1;
                return drc;
            }
        }
        return (long)UTILITY_SUCCESS;
    }

    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (len == 0U) {
        return 0;
    }
    s->bytes_in += (uint64_t)len;

    if (s->codec == UTILITY_CODEC_RAW) {
        return decomp_emit_downstream(s, buf, len);
    }

    if (s->codec == UTILITY_CODEC_GZIP) {
        return gz_sink_pump(s, (const unsigned char *)buf, len, 0);
    }

    if (s->codec == UTILITY_CODEC_XZ) {
        return xz_sink_pump(s, (const unsigned char *)buf, len, 0);
    }

    if (s->codec == UTILITY_CODEC_ZSTD) {
        return zstd_sink_pump(s, (const unsigned char *)buf, len, 0);
    }

    return (long)UTILITY_ERR_NOT_IMPLEMENTED;
}

void utility_decomp_sink_destroy(utility_decomp_sink_t *s) {
    if (!s) {
        return;
    }
    if (s->codec_state) {
        if (s->codec == UTILITY_CODEC_XZ) {
            utility_xz_dec_destroy((utility_xz_dec_t *)s->codec_state);
        } else if (s->codec == UTILITY_CODEC_ZSTD) {
            utility_zstd_dec_destroy((utility_zstd_dec_t *)s->codec_state);
        }
        free(s->codec_state);
        s->codec_state = NULL;
    }
    s->initialized = 0;
}

/* --- 7. Constant-Memory Line Splitter Sink --- */

void utility_line_sink_init(utility_line_sink_t *s, utility_line_cb_fn cb, void *cb_ctx) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->cb = cb;
    s->cb_ctx = cb_ctx;
}

long utility_line_sink_write(const void *buf, size_t len, void *ctx) {
    utility_line_sink_t *s = (utility_line_sink_t *)ctx;
    const unsigned char *p;
    size_t i;

    if (!s) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    if (s->aborted) {
        return (long)UTILITY_ERROR;
    }
    if (buf == NULL && len == 0) {
        s->flushed = 1;
        if (s->len > 0 || s->truncating) {
            if (!s->truncating && s->len > 0 && s->buf[s->len - 1] == '\r') {
                s->len--;
            }
            s->buf[s->len] = '\0';
            if (s->cb && s->cb(s->buf, s->len, s->cb_ctx) != 0) {
                s->aborted = 1;
                return (long)UTILITY_ERROR;
            }
            s->len = 0;
            s->truncating = 0;
        }
        if (s->cb && s->cb(NULL, 0, s->cb_ctx) != 0) {
            s->aborted = 1;
            return (long)UTILITY_ERROR;
        }
        return (long)UTILITY_SUCCESS;
    }
    if (buf == NULL) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    p = (const unsigned char *)buf;
    for (i = 0; i < len; i++) {
        unsigned char c = p[i];
        if (c == '\n') {
            if (!s->truncating && s->len > 0 && s->buf[s->len - 1] == '\r') {
                s->len--;
            }
            s->buf[s->len] = '\0';
            if (s->cb && s->cb(s->buf, s->len, s->cb_ctx) != 0) {
                s->aborted = 1;
                return (long)UTILITY_ERROR;
            }
            s->len = 0;
            s->truncating = 0;
        } else if (!s->truncating) {
            if (s->len + 1 >= sizeof(s->buf)) {
                s->truncating = 1;
            } else {
                s->buf[s->len++] = (char)c;
            }
        }
    }
    return (long)len;
}

/* --- 8. Bridge from utility_matter.h pull stream to utility_sink_fn --- */

utility_error_t utility_stream_pump_to_sink(
    utility_stream_t *in_stream,
    utility_sink_fn sink,
    void *sink_ctx,
    uint64_t *out_bytes
) {
    unsigned char buf[UTILITY_STREAM_SCRATCH_SZ];
    uint64_t total = 0;

    if (out_bytes) {
        *out_bytes = 0;
    }
    if (!in_stream || !in_stream->read_fn || !sink) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    for (;;) {
        ssize_t n = in_stream->read_fn(in_stream->ctx, buf, sizeof(buf));
        if (n < 0) {
            return UTILITY_ERROR;
        }
        if (n == 0) {
            break;
        }
        in_stream->bytes_read += (uint64_t)n;
        total += (uint64_t)n;
        if (sink(buf, (size_t)n, sink_ctx) < 0) {
            return UTILITY_ERROR;
        }
    }

    if (out_bytes) {
        *out_bytes = total;
    }
    return utility_sink_flush(sink, sink_ctx);
}
