/******************************************************************************
- Filename:    utility_fluxmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Zero-dependency clean-room ISO C89 streaming decompression and
               compression dispatcher (pure internal GPLv3 codecs, zero external
               library links).
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "utility_fluxmatter.h"
#include "utility_rawmatter.h"
#include "utility_deflate.h"
#include "utility_xz.h"
#include "utility_zstd.h"

#define FLUX_IN_BUF_SIZE 16384U

/* --- Passthrough RAW stream --- */
typedef struct {
    utility_stream_t *upstream;
} flux_raw_ctx_t;

static ssize_t flux_raw_read(void *ctx, void *buf, size_t len) {
    flux_raw_ctx_t *rctx = (flux_raw_ctx_t *)ctx;
    size_t got = 0;
    utility_matter_status_t st;

    if (!rctx || !rctx->upstream) {
        errno = EINVAL;
        return -1;
    }
    st = utility_rawmatter_read(rctx->upstream, buf, len, &got);
    if (st != UTILITY_MATTER_OK) {
        errno = (rctx->upstream->last_errno != 0) ? rctx->upstream->last_errno : EIO;
        return -1;
    }
    return (ssize_t)got;
}

static int flux_raw_close(void *ctx) {
    free(ctx);
    return 0;
}

/* --- Clean-Room GPLv3 GZIP Pull Stream (shared utility_deflate core) --- */
typedef struct {
    utility_stream_t  *upstream;
    utility_inflate_t  inf;
    unsigned char      in_buf[FLUX_IN_BUF_SIZE];
    size_t             in_pos;
    size_t             in_len;
    int                upstream_eof;
    int                stream_done;
} flux_gz_ctx_t;

static ssize_t flux_gz_read(void *ctx, void *buf, size_t len) {
    flux_gz_ctx_t *gctx = (flux_gz_ctx_t *)ctx;
    unsigned char *out = (unsigned char *)buf;
    size_t out_total = 0U;

    if (!gctx || !gctx->upstream || (!buf && len > 0U)) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0U || gctx->stream_done) {
        return 0;
    }

    while (out_total < len) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_deflate_status_t st;

        if (gctx->in_pos >= gctx->in_len && !gctx->upstream_eof) {
            size_t got = 0U;
            utility_matter_status_t rst = utility_rawmatter_read(
                gctx->upstream, gctx->in_buf, sizeof(gctx->in_buf), &got);
            if (rst != UTILITY_MATTER_OK) {
                errno = (gctx->upstream->last_errno != 0) ? gctx->upstream->last_errno : EIO;
                return -1;
            }
            gctx->in_pos = 0U;
            gctx->in_len = got;
            if (got == 0U) {
                gctx->upstream_eof = 1;
            }
        }

        st = utility_inflate_step(
            &gctx->inf,
            gctx->in_buf + gctx->in_pos,
            gctx->in_len - gctx->in_pos,
            &in_used,
            out + out_total,
            len - out_total,
            &out_used,
            gctx->upstream_eof
        );

        gctx->in_pos += in_used;
        out_total += out_used;

        if (st == UTILITY_DEFLATE_STREAM_END) {
            gctx->stream_done = 1;
            break;
        }
        if (st == UTILITY_DEFLATE_OUT_FULL) {
            break;
        }
        if (st == UTILITY_DEFLATE_NEED_INPUT || st == UTILITY_DEFLATE_OK) {
            if (gctx->upstream_eof && gctx->in_pos >= gctx->in_len && out_used == 0U) {
                errno = EILSEQ;
                return -1;
            }
            continue;
        }

        errno = EILSEQ;
        return -1;
    }

    return (ssize_t)out_total;
}

static int flux_gz_close(void *ctx) {
    free(ctx);
    return 0;
}

/* --- Clean-Room GPLv3 XZ Pull Stream (shared utility_xz core) --- */
typedef struct {
    utility_stream_t *upstream;
    utility_xz_dec_t  dec;
    unsigned char     in_buf[FLUX_IN_BUF_SIZE];
    size_t            in_pos;
    size_t            in_len;
    int               upstream_eof;
    int               stream_done;
} flux_xz_ctx_t;

static ssize_t flux_xz_read(void *ctx, void *buf, size_t len) {
    flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)ctx;
    unsigned char *out = (unsigned char *)buf;
    size_t out_total = 0U;

    if (!xctx || !xctx->upstream || (!buf && len > 0U)) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0U || xctx->stream_done) {
        return 0;
    }

    while (out_total < len) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_xz_status_t st;

        if (xctx->in_pos >= xctx->in_len && !xctx->upstream_eof) {
            size_t got = 0U;
            utility_matter_status_t rst = utility_rawmatter_read(
                xctx->upstream, xctx->in_buf, sizeof(xctx->in_buf), &got);
            if (rst != UTILITY_MATTER_OK) {
                errno = (xctx->upstream->last_errno != 0) ? xctx->upstream->last_errno : EIO;
                return -1;
            }
            xctx->in_pos = 0U;
            xctx->in_len = got;
            if (got == 0U) {
                xctx->upstream_eof = 1;
            }
        }

        st = utility_xz_dec_step(
            &xctx->dec,
            xctx->in_buf + xctx->in_pos,
            xctx->in_len - xctx->in_pos,
            &in_used,
            out + out_total,
            len - out_total,
            &out_used,
            xctx->upstream_eof
        );

        xctx->in_pos += in_used;
        out_total += out_used;

        if (st == UTILITY_XZ_STREAM_END) {
            xctx->stream_done = 1;
            break;
        }
        if (st == UTILITY_XZ_OUT_FULL) {
            break;
        }
        if (st == UTILITY_XZ_NEED_INPUT || st == UTILITY_XZ_OK) {
            if (xctx->upstream_eof && xctx->in_pos >= xctx->in_len && out_used == 0U) {
                errno = EILSEQ;
                return -1;
            }
            continue;
        }

        errno = EILSEQ;
        return -1;
    }

    return (ssize_t)out_total;
}

static int flux_xz_close(void *ctx) {
    flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)ctx;
    if (xctx) {
        utility_xz_dec_destroy(&xctx->dec);
        free(xctx);
    }
    return 0;
}

/* --- Clean-Room GPLv3 ZSTD Pull Stream (shared utility_zstd core) --- */
typedef struct {
    utility_stream_t   *upstream;
    utility_zstd_dec_t  dec;
    unsigned char       in_buf[FLUX_IN_BUF_SIZE];
    size_t              in_pos;
    size_t              in_len;
    int                 upstream_eof;
    int                 stream_done;
} flux_zstd_ctx_t;

static ssize_t flux_zstd_read(void *ctx, void *buf, size_t len) {
    flux_zstd_ctx_t *zctx = (flux_zstd_ctx_t *)ctx;
    unsigned char *out = (unsigned char *)buf;
    size_t out_total = 0U;

    if (!zctx || !zctx->upstream || (!buf && len > 0U)) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0U || zctx->stream_done) {
        return 0;
    }

    while (out_total < len) {
        size_t in_used = 0U;
        size_t out_used = 0U;
        utility_zstd_status_t st;

        if (zctx->in_pos >= zctx->in_len && !zctx->upstream_eof) {
            size_t got = 0U;
            utility_matter_status_t rst = utility_rawmatter_read(
                zctx->upstream, zctx->in_buf, sizeof(zctx->in_buf), &got);
            if (rst != UTILITY_MATTER_OK) {
                errno = (zctx->upstream->last_errno != 0) ? zctx->upstream->last_errno : EIO;
                return -1;
            }
            zctx->in_pos = 0U;
            zctx->in_len = got;
            if (got == 0U) {
                zctx->upstream_eof = 1;
            }
        }

        st = utility_zstd_dec_step(
            &zctx->dec,
            zctx->in_buf + zctx->in_pos,
            zctx->in_len - zctx->in_pos,
            &in_used,
            out + out_total,
            len - out_total,
            &out_used,
            zctx->upstream_eof
        );

        zctx->in_pos += in_used;
        out_total += out_used;

        if (st == UTILITY_ZSTD_STREAM_END) {
            zctx->stream_done = 1;
            break;
        }
        if (st == UTILITY_ZSTD_OUT_FULL) {
            break;
        }
        if (st == UTILITY_ZSTD_NEED_INPUT || st == UTILITY_ZSTD_OK) {
            if (zctx->upstream_eof && zctx->in_pos >= zctx->in_len && out_used == 0U) {
                errno = EILSEQ;
                return -1;
            }
            continue;
        }

        errno = EILSEQ;
        return -1;
    }

    return (ssize_t)out_total;
}

static int flux_zstd_close(void *ctx) {
    flux_zstd_ctx_t *zctx = (flux_zstd_ctx_t *)ctx;
    if (zctx) {
        utility_zstd_dec_destroy(&zctx->dec);
        free(zctx);
    }
    return 0;
}

int utility_fluxmatter_has_codec(utility_format_t fmt) {
    if (fmt == UTILITY_FMT_RAW || fmt == UTILITY_FMT_GZIP ||
        fmt == UTILITY_FMT_XZ  || fmt == UTILITY_FMT_ZSTD) {
        return 1;
    }
    return 0;
}

static int has_suffix(const char *s, const char *suf) {
    size_t slen;
    size_t suflen;
    if (!s || !suf) {
        return 0;
    }
    slen = strlen(s);
    suflen = strlen(suf);
    if (slen < suflen) {
        return 0;
    }
    return strcmp(s + (slen - suflen), suf) == 0;
}

utility_format_t utility_fluxmatter_format_from_name(const char *filename) {
    if (!filename) {
        return UTILITY_FMT_RAW;
    }
    if (has_suffix(filename, ".gz") || has_suffix(filename, ".tgz")) {
        return UTILITY_FMT_GZIP;
    }
    if (has_suffix(filename, ".xz") || has_suffix(filename, ".txz")) {
        return UTILITY_FMT_XZ;
    }
    if (has_suffix(filename, ".zst") || has_suffix(filename, ".tzst")) {
        return UTILITY_FMT_ZSTD;
    }
    return UTILITY_FMT_RAW;
}

utility_matter_status_t utility_fluxmatter_open_decompress(
    utility_stream_t          *compressed_in,
    const utility_flux_opts_t *opts,
    utility_stream_t          *out_stream
) {
    utility_format_t fmt;
    uint64_t max_out;

    if (!compressed_in || !out_stream) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    fmt     = opts ? opts->fmt : UTILITY_FMT_RAW;
    max_out = opts ? opts->max_out_bytes : 0;
    memset(out_stream, 0, sizeof(*out_stream));
    out_stream->max_bytes = max_out;

    if (fmt == UTILITY_FMT_RAW) {
        flux_raw_ctx_t *rctx = (flux_raw_ctx_t *)calloc(1, sizeof(*rctx));
        if (!rctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        rctx->upstream       = compressed_in;
        out_stream->read_fn  = flux_raw_read;
        out_stream->close_fn = flux_raw_close;
        out_stream->ctx      = rctx;
        return UTILITY_MATTER_OK;
    }

    if (fmt == UTILITY_FMT_GZIP) {
        flux_gz_ctx_t *gctx = (flux_gz_ctx_t *)calloc(1, sizeof(*gctx));
        if (!gctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        gctx->upstream = compressed_in;
        utility_inflate_init(&gctx->inf, UTILITY_DEFLATE_MODE_GZIP);
        out_stream->read_fn  = flux_gz_read;
        out_stream->close_fn = flux_gz_close;
        out_stream->ctx      = gctx;
        return UTILITY_MATTER_OK;
    }

    if (fmt == UTILITY_FMT_XZ) {
        flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)calloc(1, sizeof(*xctx));
        if (!xctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        xctx->upstream = compressed_in;
        utility_xz_dec_init(&xctx->dec, UTILITY_XZ_MAX_DICT_SIZE);
        out_stream->read_fn  = flux_xz_read;
        out_stream->close_fn = flux_xz_close;
        out_stream->ctx      = xctx;
        return UTILITY_MATTER_OK;
    }

    if (fmt == UTILITY_FMT_ZSTD) {
        flux_zstd_ctx_t *zctx = (flux_zstd_ctx_t *)calloc(1, sizeof(*zctx));
        if (!zctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        zctx->upstream = compressed_in;
        utility_zstd_dec_init(&zctx->dec, UTILITY_ZSTD_MAX_WINDOW);
        out_stream->read_fn  = flux_zstd_read;
        out_stream->close_fn = flux_zstd_close;
        out_stream->ctx      = zctx;
        return UTILITY_MATTER_OK;
    }

    return UTILITY_MATTER_ERR_UNSUPPORTED;
}

utility_matter_status_t utility_fluxmatter_decompress_stream(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream,
    utility_format_t  fmt,
    uint64_t          max_out_bytes
) {
    utility_flux_opts_t fopts;
    utility_stream_t dec_stream;
    utility_matter_status_t st;

    if (!in_stream || !out_stream) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    fopts.fmt           = fmt;
    fopts.max_out_bytes = max_out_bytes;
    st = utility_fluxmatter_open_decompress(in_stream, &fopts, &dec_stream);
    if (st != UTILITY_MATTER_OK) {
        return st;
    }

    st = utility_rawmatter_copy_stream(&dec_stream, out_stream, max_out_bytes, NULL);
    utility_rawmatter_close(&dec_stream);
    return st;
}

static utility_matter_status_t flux_compress_gzip(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream
) {
    utility_deflate_t *def = (utility_deflate_t *)malloc(sizeof(*def));
    unsigned char in_buf[FLUX_IN_BUF_SIZE];
    unsigned char out_buf[FLUX_IN_BUF_SIZE];
    utility_matter_status_t st = UTILITY_MATTER_OK;
    int eof = 0;

    if (!def) {
        return UTILITY_MATTER_ERR_NOMEM;
    }
    utility_deflate_init(def, UTILITY_DEFLATE_MODE_GZIP);

    for (;;) {
        size_t got = 0U;
        size_t off = 0U;

        if (!eof) {
            st = utility_rawmatter_read(in_stream, in_buf, sizeof(in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                free(def);
                return st;
            }
            if (got == 0U) {
                eof = 1;
            }
        }

        for (;;) {
            size_t in_used = 0U;
            size_t out_used = 0U;
            utility_deflate_status_t dst = utility_deflate_step(
                def,
                in_buf + off,
                got - off,
                &in_used,
                out_buf,
                sizeof(out_buf),
                &out_used,
                eof
            );

            off += in_used;

            if (out_used > 0U) {
                st = utility_rawmatter_write_all(out_stream, out_buf, out_used);
                if (st != UTILITY_MATTER_OK) {
                    free(def);
                    return st;
                }
            }

            if (dst == UTILITY_DEFLATE_STREAM_END) {
                free(def);
                return UTILITY_MATTER_OK;
            }
            if (dst == UTILITY_DEFLATE_NEED_INPUT) {
                break;
            }
            if (dst != UTILITY_DEFLATE_OUT_FULL && dst != UTILITY_DEFLATE_OK) {
                free(def);
                return UTILITY_MATTER_ERR_CORRUPT;
            }
        }
    }
}

static utility_matter_status_t flux_compress_xz(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream
) {
    utility_xz_enc_t *enc = (utility_xz_enc_t *)malloc(sizeof(*enc));
    unsigned char in_buf[FLUX_IN_BUF_SIZE];
    unsigned char out_buf[FLUX_IN_BUF_SIZE];
    utility_matter_status_t st = UTILITY_MATTER_OK;
    int eof = 0;

    if (!enc) {
        return UTILITY_MATTER_ERR_NOMEM;
    }
    utility_xz_enc_init(enc);

    for (;;) {
        size_t got = 0U;
        size_t off = 0U;

        if (!eof) {
            st = utility_rawmatter_read(in_stream, in_buf, sizeof(in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                free(enc);
                return st;
            }
            if (got == 0U) {
                eof = 1;
            }
        }

        for (;;) {
            size_t in_used = 0U;
            size_t out_used = 0U;
            utility_xz_status_t xst = utility_xz_enc_step(
                enc,
                in_buf + off,
                got - off,
                &in_used,
                out_buf,
                sizeof(out_buf),
                &out_used,
                eof
            );

            off += in_used;

            if (out_used > 0U) {
                st = utility_rawmatter_write_all(out_stream, out_buf, out_used);
                if (st != UTILITY_MATTER_OK) {
                    free(enc);
                    return st;
                }
            }

            if (xst == UTILITY_XZ_STREAM_END) {
                free(enc);
                return UTILITY_MATTER_OK;
            }
            if (xst == UTILITY_XZ_NEED_INPUT) {
                break;
            }
            if (xst != UTILITY_XZ_OUT_FULL && xst != UTILITY_XZ_OK) {
                free(enc);
                return UTILITY_MATTER_ERR_CORRUPT;
            }
        }
    }
}

static utility_matter_status_t flux_compress_zstd(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream
) {
    utility_zstd_enc_t *enc = (utility_zstd_enc_t *)malloc(sizeof(*enc));
    unsigned char in_buf[FLUX_IN_BUF_SIZE];
    unsigned char out_buf[FLUX_IN_BUF_SIZE];
    utility_matter_status_t st = UTILITY_MATTER_OK;
    int eof = 0;

    if (!enc) {
        return UTILITY_MATTER_ERR_NOMEM;
    }
    utility_zstd_enc_init(enc);

    for (;;) {
        size_t got = 0U;
        size_t off = 0U;

        if (!eof) {
            st = utility_rawmatter_read(in_stream, in_buf, sizeof(in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                free(enc);
                return st;
            }
            if (got == 0U) {
                eof = 1;
            }
        }

        for (;;) {
            size_t in_used = 0U;
            size_t out_used = 0U;
            utility_zstd_status_t zst = utility_zstd_enc_step(
                enc,
                in_buf + off,
                got - off,
                &in_used,
                out_buf,
                sizeof(out_buf),
                &out_used,
                eof
            );

            off += in_used;

            if (out_used > 0U) {
                st = utility_rawmatter_write_all(out_stream, out_buf, out_used);
                if (st != UTILITY_MATTER_OK) {
                    free(enc);
                    return st;
                }
            }

            if (zst == UTILITY_ZSTD_STREAM_END) {
                free(enc);
                return UTILITY_MATTER_OK;
            }
            if (zst == UTILITY_ZSTD_NEED_INPUT) {
                break;
            }
            if (zst != UTILITY_ZSTD_OUT_FULL && zst != UTILITY_ZSTD_OK) {
                free(enc);
                return UTILITY_MATTER_ERR_CORRUPT;
            }
        }
    }
}

utility_matter_status_t utility_fluxmatter_compress_stream(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream,
    utility_format_t  fmt
) {
    if (!in_stream || !out_stream) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    if (fmt == UTILITY_FMT_RAW) {
        return utility_rawmatter_copy_stream(in_stream, out_stream, 0, NULL);
    }

    if (fmt == UTILITY_FMT_GZIP) {
        return flux_compress_gzip(in_stream, out_stream);
    }

    if (fmt == UTILITY_FMT_XZ) {
        return flux_compress_xz(in_stream, out_stream);
    }

    if (fmt == UTILITY_FMT_ZSTD) {
        return flux_compress_zstd(in_stream, out_stream);
    }

    return UTILITY_MATTER_ERR_UNSUPPORTED;
}
