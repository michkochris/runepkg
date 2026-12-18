/******************************************************************************
- Filename:    utility_cpio.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room GPLv3 C89 SVR4 newc CPIO payload extraction
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_CPIO_H
#define UTILITY_CPIO_H

#include "utility_defensive.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char magic[7];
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

/* Parse a 110-byte newc CPIO header */
utility_error_t utility_cpio_parse_header(const char *buf, size_t buf_len, utility_cpio_header_t *out_hdr);

/* Extract CPIO archive from an open file descriptor */
utility_error_t utility_cpio_extract(int fd, const char *dest_dir);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_CPIO_H */
