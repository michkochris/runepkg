/******************************************************************************
- Filename:    utility_fluxmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 decompression stream dispatcher with optional zlib/liblzma/libzstd backends and bomb protection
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

#if defined(RUNEPKG_HAVE_ZLIB) && !defined(UTILITY_HAVE_ZLIB)
#define UTILITY_HAVE_ZLIB 1
#endif
#if defined(RUNEPKG_HAVE_LZMA) && !defined(UTILITY_HAVE_LZMA)
#define UTILITY_HAVE_LZMA 1
#endif
#if defined(RUNEPKG_HAVE_ZSTD) && !defined(UTILITY_HAVE_ZSTD)
#define UTILITY_HAVE_ZSTD 1
#endif

#ifdef UTILITY_HAVE_ZLIB
#include <zlib.h>
#endif

#ifdef UTILITY_HAVE_LZMA
#include <lzma.h>
#endif

#ifdef UTILITY_HAVE_ZSTD
#include <zstd.h>
#endif

#define FLUX_IN_BUF_SIZE 16384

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

#ifdef UTILITY_HAVE_ZLIB
/* --- GZIP (zlib) stream --- */
typedef struct {
    utility_stream_t *upstream;
    z_stream          zs;
    unsigned char     in_buf[FLUX_IN_BUF_SIZE];
    int               eof;
    int               inited;
} flux_gz_ctx_t;

static ssize_t flux_gz_read(void *ctx, void *buf, size_t len) {
    flux_gz_ctx_t *gctx = (flux_gz_ctx_t *)ctx;

    if (!gctx || !gctx->upstream || !gctx->inited) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0 || gctx->eof) {
        return 0;
    }

    gctx->zs.next_out  = (Bytef *)buf;
    gctx->zs.avail_out = (uInt)((len > 0x7FFFFFFFU) ? 0x7FFFFFFFU : len);

    while (gctx->zs.avail_out > 0) {
        int zrc;
        if (gctx->zs.avail_in == 0) {
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                gctx->upstream, gctx->in_buf, sizeof(gctx->in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                errno = EIO;
                return -1;
            }
            if (got == 0) {
                /* Premature EOF before Z_STREAM_END */
                errno = EIO;
                return -1;
            }
            gctx->zs.next_in  = gctx->in_buf;
            gctx->zs.avail_in = (uInt)got;
        }

        zrc = inflate(&gctx->zs, Z_NO_FLUSH);
        if (zrc == Z_STREAM_END) {
            gctx->eof = 1;
            break;
        }
        if (zrc != Z_OK) {
            errno = EILSEQ;
            return -1;
        }
    }

    return (ssize_t)((unsigned char *)gctx->zs.next_out - (unsigned char *)buf);
}

static int flux_gz_close(void *ctx) {
    flux_gz_ctx_t *gctx = (flux_gz_ctx_t *)ctx;
    if (gctx) {
        if (gctx->inited) {
            inflateEnd(&gctx->zs);
        }
        free(gctx);
    }
    return 0;
}
#endif /* UTILITY_HAVE_ZLIB */

#ifdef UTILITY_HAVE_LZMA
/* --- XZ (liblzma) stream --- */
typedef struct {
    utility_stream_t *upstream;
    lzma_stream       ls;
    unsigned char     in_buf[FLUX_IN_BUF_SIZE];
    int               eof;
    int               inited;
} flux_xz_ctx_t;

static ssize_t flux_xz_read(void *ctx, void *buf, size_t len) {
    flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)ctx;
    lzma_action action = LZMA_RUN;

    if (!xctx || !xctx->upstream || !xctx->inited) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0 || xctx->eof) {
        return 0;
    }

    xctx->ls.next_out  = (uint8_t *)buf;
    xctx->ls.avail_out = len;

    while (xctx->ls.avail_out > 0) {
        lzma_ret lrc;
        if (xctx->ls.avail_in == 0) {
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                xctx->upstream, xctx->in_buf, sizeof(xctx->in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                errno = EIO;
                return -1;
            }
            if (got == 0) {
                action = LZMA_FINISH;
            } else {
                xctx->ls.next_in  = xctx->in_buf;
                xctx->ls.avail_in = got;
            }
        }

        lrc = lzma_code(&xctx->ls, action);
        if (lrc == LZMA_STREAM_END) {
            xctx->eof = 1;
            break;
        }
        if (lrc != LZMA_OK) {
            errno = EILSEQ;
            return -1;
        }
    }

    return (ssize_t)(len - xctx->ls.avail_out);
}

static int flux_xz_close(void *ctx) {
    flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)ctx;
    if (xctx) {
        if (xctx->inited) {
            lzma_end(&xctx->ls);
        }
        free(xctx);
    }
    return 0;
}
#endif /* UTILITY_HAVE_LZMA */

#ifdef UTILITY_HAVE_ZSTD
/* --- ZSTD (libzstd) stream --- */
typedef struct {
    utility_stream_t *upstream;
    ZSTD_DStream     *ds;
    unsigned char     in_buf[FLUX_IN_BUF_SIZE];
    ZSTD_inBuffer     zin;
    int               eof;
} flux_zst_ctx_t;

static ssize_t flux_zst_read(void *ctx, void *buf, size_t len) {
    flux_zst_ctx_t *zctx = (flux_zst_ctx_t *)ctx;
    ZSTD_outBuffer zout;

    if (!zctx || !zctx->upstream || !zctx->ds) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0 || zctx->eof) {
        return 0;
    }

    zout.dst  = buf;
    zout.size = len;
    zout.pos  = 0;

    while (zout.pos < zout.size) {
        size_t zrc;
        if (zctx->zin.pos >= zctx->zin.size) {
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                zctx->upstream, zctx->in_buf, sizeof(zctx->in_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                errno = EIO;
                return -1;
            }
            if (got == 0) {
                zctx->eof = 1;
                break;
            }
            zctx->zin.src  = zctx->in_buf;
            zctx->zin.size = got;
            zctx->zin.pos  = 0;
        }

        zrc = ZSTD_decompressStream(zctx->ds, &zout, &zctx->zin);
        if (ZSTD_isError(zrc)) {
            errno = EILSEQ;
            return -1;
        }
        if (zrc == 0 && zout.pos > 0) {
            break;
        }
    }

    return (ssize_t)zout.pos;
}

static int flux_zst_close(void *ctx) {
    flux_zst_ctx_t *zctx = (flux_zst_ctx_t *)ctx;
    if (zctx) {
        if (zctx->ds) {
            ZSTD_freeDStream(zctx->ds);
        }
        free(zctx);
    }
    return 0;
}
#endif /* UTILITY_HAVE_ZSTD */

int utility_fluxmatter_has_codec(utility_format_t fmt) {
    if (fmt == UTILITY_FMT_RAW) {
        return 1;
    }
#ifdef UTILITY_HAVE_ZLIB
    if (fmt == UTILITY_FMT_GZIP) {
        return 1;
    }
#endif
#ifdef UTILITY_HAVE_LZMA
    if (fmt == UTILITY_FMT_XZ) {
        return 1;
    }
#endif
#ifdef UTILITY_HAVE_ZSTD
    if (fmt == UTILITY_FMT_ZSTD) {
        return 1;
    }
#endif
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

#ifdef UTILITY_HAVE_ZLIB
    if (fmt == UTILITY_FMT_GZIP) {
        flux_gz_ctx_t *gctx = (flux_gz_ctx_t *)calloc(1, sizeof(*gctx));
        if (!gctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        gctx->upstream = compressed_in;
        /* 16 + MAX_WBITS enables gzip header decoding */
        if (inflateInit2(&gctx->zs, 16 + MAX_WBITS) != Z_OK) {
            free(gctx);
            return UTILITY_MATTER_ERR_FORMAT;
        }
        gctx->inited         = 1;
        out_stream->read_fn  = flux_gz_read;
        out_stream->close_fn = flux_gz_close;
        out_stream->ctx      = gctx;
        return UTILITY_MATTER_OK;
    }
#endif

#ifdef UTILITY_HAVE_LZMA
    if (fmt == UTILITY_FMT_XZ) {
        flux_xz_ctx_t *xctx = (flux_xz_ctx_t *)calloc(1, sizeof(*xctx));
        if (!xctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        xctx->upstream = compressed_in;
        if (lzma_stream_decoder(&xctx->ls, (uint64_t)128 * 1024 * 1024, LZMA_CONCATENATED) != LZMA_OK) {
            free(xctx);
            return UTILITY_MATTER_ERR_FORMAT;
        }
        xctx->inited         = 1;
        out_stream->read_fn  = flux_xz_read;
        out_stream->close_fn = flux_xz_close;
        out_stream->ctx      = xctx;
        return UTILITY_MATTER_OK;
    }
#endif

#ifdef UTILITY_HAVE_ZSTD
    if (fmt == UTILITY_FMT_ZSTD) {
        flux_zst_ctx_t *zctx = (flux_zst_ctx_t *)calloc(1, sizeof(*zctx));
        if (!zctx) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        zctx->upstream = compressed_in;
        zctx->ds = ZSTD_createDStream();
        if (!zctx->ds) {
            free(zctx);
            return UTILITY_MATTER_ERR_NOMEM;
        }
        ZSTD_initDStream(zctx->ds);
        out_stream->read_fn  = flux_zst_read;
        out_stream->close_fn = flux_zst_close;
        out_stream->ctx      = zctx;
        return UTILITY_MATTER_OK;
    }
#endif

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

/* --- Compression Implementations --- */

#ifdef UTILITY_HAVE_ZLIB
static utility_matter_status_t compress_gzip(utility_stream_t *in, utility_stream_t *out) {
    z_stream zs;
    unsigned char in_buf[16384];
    unsigned char out_buf[16384];
    size_t got = 0;
    utility_matter_status_t st;
    int flush;

    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return UTILITY_MATTER_ERR_FORMAT;
    }

    do {
        st = utility_rawmatter_read(in, in_buf, sizeof(in_buf), &got);
        if (st != UTILITY_MATTER_OK) {
            deflateEnd(&zs);
            return st;
        }
        flush = (got == 0) ? Z_FINISH : Z_NO_FLUSH;
        zs.next_in = in_buf;
        zs.avail_in = (uInt)got;

        do {
            size_t written = 0;
            zs.next_out = out_buf;
            zs.avail_out = sizeof(out_buf);

            if (deflate(&zs, flush) == Z_STREAM_ERROR) {
                deflateEnd(&zs);
                return UTILITY_MATTER_ERR_CORRUPT;
            }

            written = sizeof(out_buf) - zs.avail_out;
            if (written > 0) {
                st = utility_rawmatter_write_all(out, out_buf, written);
                if (st != UTILITY_MATTER_OK) {
                    deflateEnd(&zs);
                    return st;
                }
            }
        } while (zs.avail_out == 0);

    } while (flush != Z_FINISH);

    deflateEnd(&zs);
    return UTILITY_MATTER_OK;
}
#endif

#ifdef UTILITY_HAVE_LZMA
static utility_matter_status_t compress_xz(utility_stream_t *in, utility_stream_t *out) {
    lzma_stream ls = LZMA_STREAM_INIT;
    unsigned char in_buf[16384];
    unsigned char out_buf[16384];
    size_t got = 0;
    utility_matter_status_t st;
    lzma_action action;

    if (lzma_easy_encoder(&ls, 6, LZMA_CHECK_CRC64) != LZMA_OK) {
        return UTILITY_MATTER_ERR_FORMAT;
    }

    do {
        st = utility_rawmatter_read(in, in_buf, sizeof(in_buf), &got);
        if (st != UTILITY_MATTER_OK) {
            lzma_end(&ls);
            return st;
        }
        action = (got == 0) ? LZMA_FINISH : LZMA_RUN;
        ls.next_in = in_buf;
        ls.avail_in = got;

        do {
            lzma_ret lrc;
            size_t written;
            ls.next_out = out_buf;
            ls.avail_out = sizeof(out_buf);

            lrc = lzma_code(&ls, action);
            if (lrc != LZMA_OK && lrc != LZMA_STREAM_END) {
                lzma_end(&ls);
                return UTILITY_MATTER_ERR_CORRUPT;
            }

            written = sizeof(out_buf) - ls.avail_out;
            if (written > 0) {
                st = utility_rawmatter_write_all(out, out_buf, written);
                if (st != UTILITY_MATTER_OK) {
                    lzma_end(&ls);
                    return st;
                }
            }
        } while (ls.avail_out == 0);

    } while (action != LZMA_FINISH);

    lzma_end(&ls);
    return UTILITY_MATTER_OK;
}
#endif

#ifdef UTILITY_HAVE_ZSTD
static utility_matter_status_t compress_zstd(utility_stream_t *in, utility_stream_t *out) {
    ZSTD_CCtx *cctx = ZSTD_createCCtx();
    unsigned char in_buf[16384];
    unsigned char out_buf[16384];
    size_t got = 0;
    utility_matter_status_t st;
    ZSTD_EndDirective mode;

    if (!cctx) return UTILITY_MATTER_ERR_NOMEM;

    do {
        st = utility_rawmatter_read(in, in_buf, sizeof(in_buf), &got);
        if (st != UTILITY_MATTER_OK) {
            ZSTD_freeCCtx(cctx);
            return st;
        }
        mode = (got == 0) ? ZSTD_e_end : ZSTD_e_continue;

        {
            ZSTD_inBuffer input;
            int finished = 0;
            input.src = in_buf;
            input.size = got;
            input.pos = 0;

            while (!finished) {
                ZSTD_outBuffer output;
                size_t remaining;
                output.dst = out_buf;
                output.size = sizeof(out_buf);
                output.pos = 0;

                remaining = ZSTD_compressStream2(cctx, &output, &input, mode);
                if (ZSTD_isError(remaining)) {
                    ZSTD_freeCCtx(cctx);
                    return UTILITY_MATTER_ERR_CORRUPT;
                }
                if (output.pos > 0) {
                    st = utility_rawmatter_write_all(out, out_buf, output.pos);
                    if (st != UTILITY_MATTER_OK) {
                        ZSTD_freeCCtx(cctx);
                        return st;
                    }
                }
                if (mode == ZSTD_e_continue) {
                    finished = (input.pos == input.size);
                } else {
                    finished = (remaining == 0);
                }
            }
        }
    } while (mode != ZSTD_e_end);

    ZSTD_freeCCtx(cctx);
    return UTILITY_MATTER_OK;
}
#endif

utility_matter_status_t utility_fluxmatter_compress_stream(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream,
    utility_format_t  fmt
) {
    if (!in_stream || !out_stream) return UTILITY_MATTER_ERR_INVAL;

    if (fmt == UTILITY_FMT_RAW) {
        return utility_rawmatter_copy_stream(in_stream, out_stream, 0, NULL);
    }

#ifdef UTILITY_HAVE_ZLIB
    if (fmt == UTILITY_FMT_GZIP) {
        return compress_gzip(in_stream, out_stream);
    }
#endif

#ifdef UTILITY_HAVE_LZMA
    if (fmt == UTILITY_FMT_XZ) {
        return compress_xz(in_stream, out_stream);
    }
#endif

#ifdef UTILITY_HAVE_ZSTD
    if (fmt == UTILITY_FMT_ZSTD) {
        return compress_zstd(in_stream, out_stream);
    }
#endif

    /* Fallback to RAW uncompressed stream if codec macro is missing */
    return utility_rawmatter_copy_stream(in_stream, out_stream, 0, NULL);
}
