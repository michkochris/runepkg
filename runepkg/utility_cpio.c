/******************************************************************************
- Filename:    utility_cpio.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room GPLv3 C89 SVR4 newc CPIO payload extraction
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_cpio.h"
#include "utility_utilities.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>

static unsigned long parse_hex8(const char *s) {
    char buf[9];
    memcpy(buf, s, 8);
    buf[8] = '\0';
    return strtoul(buf, NULL, 16);
}

utility_error_t utility_cpio_parse_header(const char *buf, size_t buf_len, utility_cpio_header_t *out_hdr) {
    if (!buf || !out_hdr || buf_len < 110) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    memcpy(out_hdr->magic, buf, 6);
    out_hdr->magic[6] = '\0';

    if (strcmp(out_hdr->magic, "070701") != 0 && strcmp(out_hdr->magic, "070702") != 0) {
        return UTILITY_ERROR_INVALID_INPUT; /* Not newc/crc */
    }

    out_hdr->ino       = parse_hex8(buf + 6);
    out_hdr->mode      = parse_hex8(buf + 14);
    out_hdr->uid       = parse_hex8(buf + 22);
    out_hdr->gid       = parse_hex8(buf + 30);
    out_hdr->nlink     = parse_hex8(buf + 38);
    out_hdr->mtime     = parse_hex8(buf + 46);
    out_hdr->filesize  = parse_hex8(buf + 54);
    out_hdr->devmajor  = parse_hex8(buf + 62);
    out_hdr->devminor  = parse_hex8(buf + 70);
    out_hdr->rdevmajor = parse_hex8(buf + 78);
    out_hdr->rdevminor = parse_hex8(buf + 86);
    out_hdr->namesize  = parse_hex8(buf + 94);
    out_hdr->check     = parse_hex8(buf + 102);

    return UTILITY_SUCCESS;
}

utility_error_t utility_cpio_extract(int fd, const char *dest_dir) {
    char hdr_buf[110];
    utility_cpio_header_t hdr;
    ssize_t n;

    (void)dest_dir; /* Stubbed */

    while ((n = read(fd, hdr_buf, 110)) == 110) {
        if (utility_cpio_parse_header(hdr_buf, 110, &hdr) != UTILITY_SUCCESS) {
            break;
        }
        /* Implementation stub for extraction... */
    }
    return UTILITY_SUCCESS;
}
