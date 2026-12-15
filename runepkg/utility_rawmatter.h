/******************************************************************************
- Filename:    utility_rawmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Safe zero-shell chunked I/O stream engine with byte-limit bomb guards and POSIX rlimit enforcement
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_RAWMATTER_H
#define UTILITY_RAWMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
    int close_on_finish;
} utility_raw_fd_ctx_t;

typedef utility_raw_fd_ctx_t runepkg_raw_fd_ctx_t;

typedef struct {
    const unsigned char *data;
    size_t               len;
    size_t               pos;
} utility_raw_mem_ctx_t;

typedef utility_raw_mem_ctx_t runepkg_raw_mem_ctx_t;

/*
 * Initializes a stream over an existing POSIX file descriptor.
 */
void utility_rawmatter_init_fd_stream(
    utility_stream_t     *stream,
    utility_raw_fd_ctx_t *fd_ctx,
    int                   fd,
    int                   close_on_finish,
    uint64_t              max_bytes
);

/*
 * Initializes a read-only stream over an in-memory buffer.
 */
void utility_rawmatter_init_mem_stream(
    utility_stream_t      *stream,
    utility_raw_mem_ctx_t *mem_ctx,
    const unsigned char   *data,
    size_t                 len,
    uint64_t               max_bytes
);

/*
 * Reads up to len bytes with EINTR retry and max_bytes bomb protection.
 * Sets *out_got to actual bytes read (0 on clean EOF).
 */
utility_matter_status_t utility_rawmatter_read(
    utility_stream_t *stream,
    void             *buf,
    size_t            len,
    size_t           *out_got
);

/*
 * Reads exactly len bytes; returns UTILITY_MATTER_ERR_CORRUPT on premature EOF.
 */
utility_matter_status_t utility_rawmatter_read_exact(
    utility_stream_t *stream,
    void             *buf,
    size_t            len
);

/*
 * Writes all len bytes with EINTR retry and max_bytes enforcement.
 */
utility_matter_status_t utility_rawmatter_write_all(
    utility_stream_t *stream,
    const void       *buf,
    size_t            len
);

/*
 * Copies up to max_copy bytes (0 = until EOF) from src to dst in safe chunks.
 */
utility_matter_status_t utility_rawmatter_copy_stream(
    utility_stream_t *src,
    utility_stream_t *dst,
    uint64_t          max_copy,
    uint64_t         *out_copied
);

/*
 * Closes the underlying stream handle if a close callback is present.
 */
utility_matter_status_t utility_rawmatter_close(utility_stream_t *stream);

/*
 * Applies POSIX rlimit caps (RLIMIT_FSIZE and optional RLIMIT_AS) to guard
 * against decompression or extraction bombs (0 = leave unchanged).
 */
utility_matter_status_t utility_rawmatter_apply_rlimits(
    uint64_t max_fsize_bytes,
    uint64_t max_as_bytes
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_RAWMATTER_H */
