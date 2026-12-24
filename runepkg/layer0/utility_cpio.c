/******************************************************************************
- Filename:    utility_cpio.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Clean-room GPLv3 ANSI C89 SVR4 newc/crc CPIO streaming parser
               with bounded sub-streams, symlink decoding, and deferred-payload
               hardlink metadata exposure (zero external libraries).
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_cpio.h"
#include "utility_rawmatter.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int cpio_parse_hex8(const char *s, unsigned long *out_val) {
    unsigned long val = 0;
    int i;
    if (!s || !out_val) {
        return -1;
    }
    for (i = 0; i < 8; i++) {
        unsigned char c = (unsigned char)s[i];
        unsigned long nib;
        if (c >= '0' && c <= '9') {
            nib = (unsigned long)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            nib = (unsigned long)(10 + (c - 'a'));
        } else if (c >= 'A' && c <= 'F') {
            nib = (unsigned long)(10 + (c - 'A'));
        } else {
            return -1;
        }
        val = (val << 4) | nib;
    }
    *out_val = val;
    return 0;
}

utility_error_t utility_cpio_parse_header(
    const char *buf,
    size_t buf_len,
    utility_cpio_header_t *out_hdr
) {
    if (!buf || !out_hdr || buf_len < 110) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    memcpy(out_hdr->magic, buf, 6);
    out_hdr->magic[6] = '\0';

    if (strcmp(out_hdr->magic, "070701") != 0 &&
        strcmp(out_hdr->magic, "070702") != 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    if (cpio_parse_hex8(buf + 6,   &out_hdr->ino)       != 0 ||
        cpio_parse_hex8(buf + 14,  &out_hdr->mode)      != 0 ||
        cpio_parse_hex8(buf + 22,  &out_hdr->uid)       != 0 ||
        cpio_parse_hex8(buf + 30,  &out_hdr->gid)       != 0 ||
        cpio_parse_hex8(buf + 38,  &out_hdr->nlink)     != 0 ||
        cpio_parse_hex8(buf + 46,  &out_hdr->mtime)     != 0 ||
        cpio_parse_hex8(buf + 54,  &out_hdr->filesize)  != 0 ||
        cpio_parse_hex8(buf + 62,  &out_hdr->devmajor)  != 0 ||
        cpio_parse_hex8(buf + 70,  &out_hdr->devminor)  != 0 ||
        cpio_parse_hex8(buf + 78,  &out_hdr->rdevmajor) != 0 ||
        cpio_parse_hex8(buf + 86,  &out_hdr->rdevminor) != 0 ||
        cpio_parse_hex8(buf + 94,  &out_hdr->namesize)  != 0 ||
        cpio_parse_hex8(buf + 102, &out_hdr->check)     != 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    return UTILITY_SUCCESS;
}

/* Bounded sub-stream over parent utility_stream_t for single CPIO file entry */
typedef struct {
    utility_stream_t *parent;
    uint64_t          remaining;
} cpio_sub_ctx_t;

static ssize_t cpio_sub_read(void *ctx, void *buf, size_t len) {
    cpio_sub_ctx_t *sc = (cpio_sub_ctx_t *)ctx;
    size_t want;
    size_t got = 0;
    utility_matter_status_t st;

    if (!sc || !sc->parent || !buf) {
        errno = EINVAL;
        return -1;
    }
    if (sc->remaining == 0 || len == 0) {
        return 0;
    }
    want = (sc->remaining < (uint64_t)len) ? (size_t)sc->remaining : len;
    st = utility_rawmatter_read(sc->parent, buf, want, &got);
    if (st != UTILITY_MATTER_OK) {
        errno = (sc->parent->last_errno != 0) ? sc->parent->last_errno : EIO;
        return -1;
    }
    if (got == 0 && want > 0) {
        errno = EIO;
        return -1;
    }
    sc->remaining -= (uint64_t)got;
    return (ssize_t)got;
}

static utility_matter_status_t cpio_skip_bytes(utility_stream_t *s, uint64_t count) {
    unsigned char discard[1024];
    while (count > 0) {
        size_t want = (count > sizeof(discard)) ? sizeof(discard) : (size_t)count;
        utility_matter_status_t st = utility_rawmatter_read_exact(s, discard, want);
        if (st != UTILITY_MATTER_OK) {
            return st;
        }
        count -= (uint64_t)want;
    }
    return UTILITY_MATTER_OK;
}

static utility_entry_type_t cpio_mode_to_type(unsigned long mode) {
    unsigned long ftype = mode & 0170000UL;
    if (ftype == 0040000UL) return UTILITY_ENTRY_DIR;
    if (ftype == 0120000UL) return UTILITY_ENTRY_SYMLINK;
    if (ftype == 0020000UL) return UTILITY_ENTRY_CHR;
    if (ftype == 0060000UL) return UTILITY_ENTRY_BLK;
    if (ftype == 0010000UL) return UTILITY_ENTRY_FIFO;
    return UTILITY_ENTRY_REG;
}

utility_matter_status_t utility_cpio_iterate(
    utility_stream_t          *cpio_stream,
    const utility_cpio_opts_t *opts,
    utility_cpio_entry_cb      cb,
    void                      *user_ctx
) {
    uint64_t total_payload = 0;
    uint64_t max_entry = opts ? opts->max_entry_bytes : 0;
    uint64_t max_total = opts ? opts->max_total_bytes : 0;
    int strip_dot = opts ? opts->strip_leading_dot : 1;

    if (!cpio_stream || !cb) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    for (;;) {
        char hdr_buf[110];
        size_t hdr_read = 0;
        utility_cpio_entry_t entry;
        utility_matter_status_t st;
        size_t name_pad;
        size_t data_pad;
        char raw_name[PATH_MAX];
        const char *norm_p;
        size_t nlen;

        /* Read 110-byte CPIO header (allow clean EOF only on exact entry boundary) */
        while (hdr_read < 110) {
            size_t got = 0;
            st = utility_rawmatter_read(cpio_stream, hdr_buf + hdr_read, 110 - hdr_read, &got);
            if (st != UTILITY_MATTER_OK) {
                return st;
            }
            if (got == 0) {
                if (hdr_read == 0) {
                    return UTILITY_MATTER_OK;
                }
                return UTILITY_MATTER_ERR_CORRUPT;
            }
            hdr_read += got;
        }

        memset(&entry, 0, sizeof(entry));
        if (utility_cpio_parse_header(hdr_buf, 110, &entry.hdr) != UTILITY_SUCCESS) {
            return UTILITY_MATTER_ERR_FORMAT;
        }

        if (entry.hdr.namesize == 0 || entry.hdr.namesize >= PATH_MAX) {
            return UTILITY_MATTER_ERR_LIMIT;
        }

        st = utility_rawmatter_read_exact(cpio_stream, raw_name, (size_t)entry.hdr.namesize);
        if (st != UTILITY_MATTER_OK) {
            return st;
        }
        raw_name[entry.hdr.namesize - 1] = '\0';

        name_pad = (size_t)((4UL - ((110UL + entry.hdr.namesize) & 3UL)) & 3UL);
        if (name_pad > 0) {
            st = cpio_skip_bytes(cpio_stream, (uint64_t)name_pad);
            if (st != UTILITY_MATTER_OK) {
                return st;
            }
        }

        /* SVR4 CPIO end-of-archive marker */
        if (strcmp(raw_name, "TRAILER!!!") == 0) {
            return UTILITY_MATTER_OK;
        }

        if (max_entry > 0 && (uint64_t)entry.hdr.filesize > max_entry) {
            return UTILITY_MATTER_ERR_LIMIT;
        }
        if (max_total > 0) {
            if ((uint64_t)entry.hdr.filesize > max_total - total_payload) {
                return UTILITY_MATTER_ERR_LIMIT;
            }
        }
        total_payload += (uint64_t)entry.hdr.filesize;

        norm_p = raw_name;
        if (strip_dot) {
            while (norm_p[0] == '.' && norm_p[1] == '/') {
                norm_p += 2;
            }
        }
        nlen = strlen(norm_p);
        if (nlen >= sizeof(entry.path)) {
            return UTILITY_MATTER_ERR_LIMIT;
        }
        memcpy(entry.path, norm_p, nlen + 1U);

        entry.type = cpio_mode_to_type(entry.hdr.mode);
        data_pad = (size_t)((4UL - (entry.hdr.filesize & 3UL)) & 3UL);

        if (entry.type == UTILITY_ENTRY_SYMLINK) {
            if (entry.hdr.filesize >= sizeof(entry.linkname)) {
                return UTILITY_MATTER_ERR_LIMIT;
            }
            if (entry.hdr.filesize > 0) {
                st = utility_rawmatter_read_exact(
                    cpio_stream, entry.linkname, (size_t)entry.hdr.filesize
                );
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
                entry.linkname[entry.hdr.filesize] = '\0';
            }
            if (data_pad > 0) {
                st = cpio_skip_bytes(cpio_stream, (uint64_t)data_pad);
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
            }
            st = cb(&entry, NULL, user_ctx);
            if (st != UTILITY_MATTER_OK) {
                return st;
            }
        } else if (entry.type == UTILITY_ENTRY_REG) {
            utility_stream_t sub_stream;
            cpio_sub_ctx_t sub_ctx;

            memset(&sub_stream, 0, sizeof(sub_stream));
            sub_ctx.parent = cpio_stream;
            sub_ctx.remaining = (uint64_t)entry.hdr.filesize;
            sub_stream.read_fn = cpio_sub_read;
            sub_stream.ctx = &sub_ctx;
            sub_stream.max_bytes = 0; /* cpio_sub_ctx_t.remaining enforces exact filesize & clean EOF */

            st = cb(&entry, (entry.hdr.filesize > 0) ? &sub_stream : NULL, user_ctx);
            if (st != UTILITY_MATTER_OK) {
                return st;
            }

            /* Drain any unread bytes of this entry + 4-byte alignment padding */
            if (sub_ctx.remaining > 0) {
                st = cpio_skip_bytes(cpio_stream, sub_ctx.remaining);
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
            }
            if (data_pad > 0) {
                st = cpio_skip_bytes(cpio_stream, (uint64_t)data_pad);
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
            }
        } else {
            /* Non-regular entry (directory, device, fifo): skip any payload + pad */
            if (entry.hdr.filesize > 0) {
                st = cpio_skip_bytes(cpio_stream, (uint64_t)entry.hdr.filesize);
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
            }
            if (data_pad > 0) {
                st = cpio_skip_bytes(cpio_stream, (uint64_t)data_pad);
                if (st != UTILITY_MATTER_OK) {
                    return st;
                }
            }
            st = cb(&entry, NULL, user_ctx);
            if (st != UTILITY_MATTER_OK) {
                return st;
            }
        }
    }
}

/* --- Simple jailed extractor for backward-compatible utility_cpio_extract() --- */

static int cpio_simple_mkdir_p(const char *path, mode_t mode) {
    char tmp[PATH_MAX];
    size_t len;
    char *p;
    if (!path || path[0] == '\0') return -1;
    len = strlen(path);
    if (len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1U);
    if (len > 1 && tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

static int cpio_is_safe_rel(const char *p) {
    size_t len;
    if (!p) return 0;
    if (strcmp(p, "..") == 0 || strncmp(p, "../", 3) == 0 || strstr(p, "/../") != NULL) {
        return 0;
    }
    len = strlen(p);
    if (len >= 3 && strcmp(p + len - 3, "/..") == 0) {
        return 0;
    }
    return 1;
}

static utility_matter_status_t cpio_simple_extract_cb(
    const utility_cpio_entry_t *entry,
    utility_stream_t           *payload_stream,
    void                       *user_ctx
) {
    const char *dest_dir = (const char *)user_ctx;
    const char *rel = entry->path;
    char full[PATH_MAX];
    char parent[PATH_MAX];
    char *slash;
    size_t dlen, rlen;

    while (*rel == '/') rel++;
    if (*rel == '\0' || strcmp(rel, ".") == 0) {
        return UTILITY_MATTER_OK;
    }
    if (!cpio_is_safe_rel(rel)) {
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    dlen = strlen(dest_dir);
    rlen = strlen(rel);
    if (dlen + 1U + rlen >= sizeof(full)) {
        return UTILITY_MATTER_ERR_LIMIT;
    }
    memcpy(full, dest_dir, dlen);
    if (dlen > 0 && dest_dir[dlen - 1] != '/') {
        full[dlen++] = '/';
    }
    memcpy(full + dlen, rel, rlen + 1U);

    if (entry->type == UTILITY_ENTRY_DIR) {
        if (cpio_simple_mkdir_p(full, (mode_t)(entry->hdr.mode & 07777UL) ? (mode_t)(entry->hdr.mode & 07777UL) : 0755) != 0) {
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    memcpy(parent, full, strlen(full) + 1U);
    slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        (void)cpio_simple_mkdir_p(parent, 0755);
    }

    if (entry->type == UTILITY_ENTRY_SYMLINK) {
        if (!cpio_is_safe_rel(entry->linkname)) {
            return UTILITY_MATTER_ERR_BOUNDARY;
        }
        (void)unlink(full);
        if (symlink(entry->linkname, full) != 0) {
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_REG) {
        int out_fd;
        mode_t fmode = (mode_t)(entry->hdr.mode & 07777UL);
        if (fmode == 0) fmode = 0644;
        (void)unlink(full);
        out_fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, fmode);
        if (out_fd < 0) {
            return UTILITY_MATTER_ERR_IO;
        }
        if (payload_stream && entry->hdr.filesize > 0) {
            unsigned char buf[4096];
            size_t got = 0;
            for (;;) {
                utility_matter_status_t st = utility_rawmatter_read(payload_stream, buf, sizeof(buf), &got);
                if (st != UTILITY_MATTER_OK) {
                    close(out_fd);
                    return st;
                }
                if (got == 0) break;
                {
                    size_t off = 0;
                    while (off < got) {
                        ssize_t w = write(out_fd, buf + off, got - off);
                        if (w < 0) {
                            if (errno == EINTR) continue;
                            close(out_fd);
                            return UTILITY_MATTER_ERR_IO;
                        }
                        off += (size_t)w;
                    }
                }
            }
        }
        (void)chmod(full, fmode);
        close(out_fd);
    }
    return UTILITY_MATTER_OK;
}

utility_error_t utility_cpio_extract(int fd, const char *dest_dir) {
    utility_stream_t in_s;
    utility_raw_fd_ctx_t fd_ctx;
    utility_cpio_opts_t opts;
    utility_matter_status_t st;

    if (fd < 0 || !dest_dir || dest_dir[0] == '\0') {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    if (cpio_simple_mkdir_p(dest_dir, 0755) != 0) {
        return UTILITY_ERROR;
    }
    utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 0, 0);
    opts.max_entry_bytes = (uint64_t)(128UL * 1024UL * 1024UL);
    opts.max_total_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    opts.strip_leading_dot = 1;
    st = utility_cpio_iterate(&in_s, &opts, cpio_simple_extract_cb, (void *)dest_dir);
    return (st == UTILITY_MATTER_OK) ? UTILITY_SUCCESS : UTILITY_ERROR;
}
