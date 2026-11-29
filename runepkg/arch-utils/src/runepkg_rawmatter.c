/******************************************************************************
- Filename:    runepkg_rawmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 chunked I/O stream engine with extraction bomb limits and POSIX rlimit enforcement
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "runepkg_rawmatter.h"

static ssize_t raw_fd_read(void *ctx, void *buf, size_t len) {
    runepkg_raw_fd_ctx_t *fctx = (runepkg_raw_fd_ctx_t *)ctx;
    ssize_t n;

    if (!fctx || fctx->fd < 0) {
        errno = EBADF;
        return -1;
    }
    do {
        n = read(fctx->fd, buf, len);
    } while (n < 0 && errno == EINTR);
    return n;
}

static ssize_t raw_fd_write(void *ctx, const void *buf, size_t len) {
    runepkg_raw_fd_ctx_t *fctx = (runepkg_raw_fd_ctx_t *)ctx;
    ssize_t n;

    if (!fctx || fctx->fd < 0) {
        errno = EBADF;
        return -1;
    }
    do {
        n = write(fctx->fd, buf, len);
    } while (n < 0 && errno == EINTR);
    return n;
}

static int raw_fd_close(void *ctx) {
    runepkg_raw_fd_ctx_t *fctx = (runepkg_raw_fd_ctx_t *)ctx;
    int rc = 0;

    if (!fctx) {
        return 0;
    }
    if (fctx->close_on_finish && fctx->fd >= 0) {
        rc = close(fctx->fd);
        fctx->fd = -1;
    }
    return rc;
}

static ssize_t raw_mem_read(void *ctx, void *buf, size_t len) {
    runepkg_raw_mem_ctx_t *mctx = (runepkg_raw_mem_ctx_t *)ctx;
    size_t avail;
    size_t take;

    if (!mctx || !mctx->data) {
        errno = EINVAL;
        return -1;
    }
    if (mctx->pos >= mctx->len) {
        return 0;
    }
    avail = mctx->len - mctx->pos;
    take = (len < avail) ? len : avail;
    memcpy(buf, mctx->data + mctx->pos, take);
    mctx->pos += take;
    return (ssize_t)take;
}

void runepkg_rawmatter_init_fd_stream(
    runepkg_stream_t     *stream,
    runepkg_raw_fd_ctx_t *fd_ctx,
    int                   fd,
    int                   close_on_finish,
    uint64_t              max_bytes
) {
    if (!stream || !fd_ctx) {
        return;
    }
    fd_ctx->fd = fd;
    fd_ctx->close_on_finish = close_on_finish;
    memset(stream, 0, sizeof(*stream));
    stream->read_fn = raw_fd_read;
    stream->write_fn = raw_fd_write;
    stream->close_fn = raw_fd_close;
    stream->ctx = fd_ctx;
    stream->max_bytes = max_bytes;
}

void runepkg_rawmatter_init_mem_stream(
    runepkg_stream_t      *stream,
    runepkg_raw_mem_ctx_t *mem_ctx,
    const unsigned char   *data,
    size_t                 len,
    uint64_t               max_bytes
) {
    if (!stream || !mem_ctx) {
        return;
    }
    mem_ctx->data = data;
    mem_ctx->len = len;
    mem_ctx->pos = 0;
    memset(stream, 0, sizeof(*stream));
    stream->read_fn = raw_mem_read;
    stream->ctx = mem_ctx;
    stream->max_bytes = max_bytes;
}

runepkg_matter_status_t runepkg_rawmatter_read(
    runepkg_stream_t *stream,
    void             *buf,
    size_t            len,
    size_t           *out_got
) {
    ssize_t n;

    if (!stream || !stream->read_fn || !buf || !out_got) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }
    *out_got = 0;
    if (len == 0) {
        return RUNEPKG_MATTER_OK;
    }
    if (stream->max_bytes > 0 && stream->bytes_read >= stream->max_bytes) {
        return RUNEPKG_MATTER_ERR_LIMIT;
    }

    n = stream->read_fn(stream->ctx, buf, len);
    if (n < 0) {
        stream->last_errno = errno;
        return runepkg_matter_errno_to_status(errno);
    }

    if (stream->max_bytes > 0 && (uint64_t)n > (stream->max_bytes - stream->bytes_read)) {
        stream->bytes_read = stream->max_bytes;
        return RUNEPKG_MATTER_ERR_LIMIT;
    }

    stream->bytes_read += (uint64_t)n;
    *out_got = (size_t)n;
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_rawmatter_read_exact(
    runepkg_stream_t *stream,
    void             *buf,
    size_t            len
) {
    unsigned char *dst = (unsigned char *)buf;
    size_t total = 0;

    if (!stream || !buf) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    while (total < len) {
        size_t got = 0;
        runepkg_matter_status_t st = runepkg_rawmatter_read(stream, dst + total, len - total, &got);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        if (got == 0) {
            return RUNEPKG_MATTER_ERR_CORRUPT;
        }
        total += got;
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_rawmatter_write_all(
    runepkg_stream_t *stream,
    const void       *buf,
    size_t            len
) {
    const unsigned char *src = (const unsigned char *)buf;
    size_t total = 0;

    if (!stream || !stream->write_fn || (!buf && len > 0)) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    while (total < len) {
        ssize_t n;
        if (stream->max_bytes > 0 && stream->bytes_written >= stream->max_bytes) {
            return RUNEPKG_MATTER_ERR_LIMIT;
        }
        n = stream->write_fn(stream->ctx, src + total, len - total);
        if (n < 0) {
            stream->last_errno = errno;
            return runepkg_matter_errno_to_status(errno);
        }
        if (n == 0) {
            return RUNEPKG_MATTER_ERR_IO;
        }
        if (stream->max_bytes > 0 && (uint64_t)n > (stream->max_bytes - stream->bytes_written)) {
            stream->bytes_written = stream->max_bytes;
            return RUNEPKG_MATTER_ERR_LIMIT;
        }
        stream->bytes_written += (uint64_t)n;
        total += (size_t)n;
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_rawmatter_copy_stream(
    runepkg_stream_t *src,
    runepkg_stream_t *dst,
    uint64_t          max_copy,
    uint64_t         *out_copied
) {
    unsigned char chunk[RUNEPKG_RAW_CHUNK_SIZE];
    uint64_t copied = 0;

    if (!src || !dst) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    for (;;) {
        size_t req = sizeof(chunk);
        size_t got = 0;
        runepkg_matter_status_t st;

        if (max_copy > 0) {
            uint64_t rem = max_copy - copied;
            if (rem == 0) {
                break;
            }
            if (rem < (uint64_t)req) {
                req = (size_t)rem;
            }
        }

        st = runepkg_rawmatter_read(src, chunk, req, &got);
        if (st != RUNEPKG_MATTER_OK) {
            if (out_copied) {
                *out_copied = copied;
            }
            return st;
        }
        if (got == 0) {
            break;
        }

        st = runepkg_rawmatter_write_all(dst, chunk, got);
        if (st != RUNEPKG_MATTER_OK) {
            if (out_copied) {
                *out_copied = copied;
            }
            return st;
        }
        copied += (uint64_t)got;
    }

    if (out_copied) {
        *out_copied = copied;
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_rawmatter_close(runepkg_stream_t *stream) {
    if (!stream) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }
    if (stream->close_fn) {
        if (stream->close_fn(stream->ctx) != 0) {
            stream->last_errno = errno;
            return runepkg_matter_errno_to_status(errno);
        }
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_rawmatter_apply_rlimits(
    uint64_t max_fsize_bytes,
    uint64_t max_as_bytes
) {
    struct rlimit rl;

    if (max_fsize_bytes > 0) {
        rl.rlim_cur = (rlim_t)max_fsize_bytes;
        rl.rlim_max = (rlim_t)max_fsize_bytes;
        if (setrlimit(RLIMIT_FSIZE, &rl) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    if (max_as_bytes > 0) {
        rl.rlim_cur = (rlim_t)max_as_bytes;
        rl.rlim_max = (rlim_t)max_as_bytes;
        if (setrlimit(RLIMIT_AS, &rl) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    return RUNEPKG_MATTER_OK;
}
