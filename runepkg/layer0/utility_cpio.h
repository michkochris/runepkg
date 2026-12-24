/******************************************************************************
- Filename:    utility_cpio.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Clean-room GPLv3 ANSI C89 SVR4 newc/crc CPIO streaming parser
               and payload extraction (zero external libraries).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_CPIO_H
#define UTILITY_CPIO_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_matter.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char          magic[7];
    unsigned long ino;
    unsigned long mode;
    unsigned long uid;
    unsigned long gid;
    unsigned long nlink;
    unsigned long mtime;
    unsigned long filesize;
    unsigned long devmajor;
    unsigned long devminor;
    unsigned long rdevmajor;
    unsigned long rdevminor;
    unsigned long namesize;
    unsigned long check;
} utility_cpio_header_t;

typedef struct {
    utility_cpio_header_t hdr;
    char                  path[PATH_MAX];
    char                  linkname[PATH_MAX];
    utility_entry_type_t  type;
} utility_cpio_entry_t;

typedef struct {
    uint64_t max_entry_bytes; /* 0 = unlimited */
    uint64_t max_total_bytes; /* 0 = unlimited */
    int      strip_leading_dot;
} utility_cpio_opts_t;

typedef utility_matter_status_t (*utility_cpio_entry_cb)(
    const utility_cpio_entry_t *entry,
    utility_stream_t           *payload_stream,
    void                       *user_ctx
);

/* Parse a 110-byte SVR4 newc ("070701") or crc ("070702") CPIO header */
utility_error_t utility_cpio_parse_header(
    const char *buf,
    size_t buf_len,
    utility_cpio_header_t *out_hdr
);

/* Stream-iterate SVR4 newc/crc CPIO entries from any utility_stream_t */
utility_matter_status_t utility_cpio_iterate(
    utility_stream_t          *cpio_stream,
    const utility_cpio_opts_t *opts,
    utility_cpio_entry_cb      cb,
    void                      *user_ctx
);

/* Extract CPIO archive from an open file descriptor into dest_dir */
utility_error_t utility_cpio_extract(int fd, const char *dest_dir);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_CPIO_H */
