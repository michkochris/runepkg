/******************************************************************************
- Filename:    runepkg_darkmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 ar archive stream parser (GNU/BSD/Debian .deb compatible)
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "runepkg_darkmatter.h"
#include "runepkg_neomatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_truematter.h"

#define AR_GLOBAL_MAGIC      "!<arch>\n"
#define AR_GLOBAL_MAGIC_LEN  8
#define AR_HEADER_LEN        60

typedef struct {
    runepkg_stream_t *parent;
    uint64_t          remaining;
} ar_member_ctx_t;

static ssize_t ar_member_read(void *ctx, void *buf, size_t len) {
    ar_member_ctx_t *mctx = (ar_member_ctx_t *)ctx;
    size_t want;
    size_t got = 0;
    runepkg_matter_status_t st;

    if (!mctx || !mctx->parent) {
        errno = EINVAL;
        return -1;
    }
    if (mctx->remaining == 0 || len == 0) {
        return 0;
    }

    want = ((uint64_t)len > mctx->remaining) ? (size_t)mctx->remaining : len;
    st = runepkg_rawmatter_read(mctx->parent, buf, want, &got);
    if (st != RUNEPKG_MATTER_OK) {
        errno = (mctx->parent->last_errno != 0) ? mctx->parent->last_errno : EIO;
        return -1;
    }
    mctx->remaining -= (uint64_t)got;
    return (ssize_t)got;
}

static int ar_parse_dec_field(const char *field, size_t len, uint64_t *out_val) {
    size_t i = 0;
    uint64_t val = 0;
    int saw_digit = 0;

    while (i < len && field[i] == ' ') {
        i++;
    }
    for (; i < len && field[i] != ' ' && field[i] != '\0'; i++) {
        if (!isdigit((unsigned char)field[i])) {
            return -1;
        }
        if (val > ((uint64_t)-1) / 10U) {
            return -1;
        }
        val = val * 10U + (uint64_t)(field[i] - '0');
        saw_digit = 1;
    }
    if (!saw_digit) {
        *out_val = 0;
        return 0;
    }
    *out_val = val;
    return 0;
}

static int ar_parse_oct_field(const char *field, size_t len, uint64_t *out_val) {
    size_t i = 0;
    uint64_t val = 0;

    while (i < len && field[i] == ' ') {
        i++;
    }
    for (; i < len && field[i] != ' ' && field[i] != '\0'; i++) {
        if (field[i] < '0' || field[i] > '7') {
            return -1;
        }
        val = (val << 3) | (uint64_t)(field[i] - '0');
    }
    *out_val = val;
    return 0;
}

static runepkg_matter_status_t ar_drain_bytes(runepkg_stream_t *stream, uint64_t count) {
    unsigned char sink[1024];
    while (count > 0) {
        size_t chunk = (count > sizeof(sink)) ? sizeof(sink) : (size_t)count;
        runepkg_matter_status_t st = runepkg_rawmatter_read_exact(stream, sink, chunk);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        count -= (uint64_t)chunk;
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_darkmatter_iterate(
    runepkg_stream_t    *ar_stream,
    runepkg_ar_member_cb cb,
    void                *user_ctx
) {
    unsigned char magic[AR_GLOBAL_MAGIC_LEN];
    unsigned char hdr[AR_HEADER_LEN];
    runepkg_matter_status_t st;

    if (!ar_stream || !cb) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    st = runepkg_rawmatter_read_exact(ar_stream, magic, AR_GLOBAL_MAGIC_LEN);
    if (st != RUNEPKG_MATTER_OK) {
        return (st == RUNEPKG_MATTER_ERR_CORRUPT) ? RUNEPKG_MATTER_ERR_FORMAT : st;
    }
    if (memcmp(magic, AR_GLOBAL_MAGIC, AR_GLOBAL_MAGIC_LEN) != 0) {
        return RUNEPKG_MATTER_ERR_FORMAT;
    }

    for (;;) {
        size_t got = 0;
        runepkg_ar_member_t member;
        uint64_t mtime_u = 0;
        uint64_t uid_u = 0;
        uint64_t gid_u = 0;
        uint64_t mode_u = 0;
        uint64_t size_u = 0;
        uint64_t payload_size = 0;
        int need_pad = 0;
        size_t name_len;
        ar_member_ctx_t mctx;
        runepkg_stream_t mstream;

        st = runepkg_rawmatter_read(ar_stream, hdr, 1, &got);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        if (got == 0) {
            break; /* Clean EOF */
        }
        st = runepkg_rawmatter_read_exact(ar_stream, hdr + 1, AR_HEADER_LEN - 1);
        if (st != RUNEPKG_MATTER_OK) {
            return RUNEPKG_MATTER_ERR_CORRUPT;
        }

        if (hdr[58] != '`' || hdr[59] != '\n') {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }

        memset(&member, 0, sizeof(member));
        if (ar_parse_dec_field((const char *)(hdr + 16), 12, &mtime_u) != 0 ||
            ar_parse_dec_field((const char *)(hdr + 28), 6,  &uid_u)   != 0 ||
            ar_parse_dec_field((const char *)(hdr + 34), 6,  &gid_u)   != 0 ||
            ar_parse_oct_field((const char *)(hdr + 40), 8,  &mode_u)  != 0 ||
            ar_parse_dec_field((const char *)(hdr + 48), 10, &size_u)  != 0) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }

        member.mtime = (long)mtime_u;
        member.uid   = (uid_t)uid_u;
        member.gid   = (gid_t)gid_u;
        member.mode  = (mode_t)mode_u;
        payload_size = size_u;
        need_pad     = (int)(size_u & 1U);

        /* Handle BSD extended filename "#1/<len>" */
        if (hdr[0] == '#' && hdr[1] == '1' && hdr[2] == '/') {
            uint64_t bsd_len = 0;
            if (ar_parse_dec_field((const char *)(hdr + 3), 13, &bsd_len) != 0 ||
                bsd_len == 0 || bsd_len >= sizeof(member.name) || bsd_len > payload_size) {
                return RUNEPKG_MATTER_ERR_FORMAT;
            }
            st = runepkg_rawmatter_read_exact(ar_stream, member.name, (size_t)bsd_len);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            member.name[bsd_len] = '\0';
            payload_size -= bsd_len;
        } else {
            /* Standard / GNU 16-byte space-padded filename (strip trailing '/' and spaces) */
            memcpy(member.name, hdr, 16);
            member.name[16] = '\0';
            name_len = 16;
            while (name_len > 0 && member.name[name_len - 1] == ' ') {
                member.name[--name_len] = '\0';
            }
            if (name_len > 1 && member.name[name_len - 1] == '/') {
                member.name[--name_len] = '\0';
            }
        }

        member.size = payload_size;

        mctx.parent    = ar_stream;
        mctx.remaining = payload_size;
        memset(&mstream, 0, sizeof(mstream));
        mstream.read_fn   = ar_member_read;
        mstream.ctx       = &mctx;
        mstream.max_bytes = payload_size;

        st = cb(&member, &mstream, user_ctx);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }

        /* Drain any unread bytes of this member + 2-byte alignment padding */
        if (mctx.remaining > 0) {
            st = ar_drain_bytes(ar_stream, mctx.remaining);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
        }
        if (need_pad) {
            unsigned char pad = 0;
            size_t pgot = 0;
            st = runepkg_rawmatter_read(ar_stream, &pad, 1, &pgot);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
        }
    }

    return RUNEPKG_MATTER_OK;
}

typedef struct {
    const char *out_dir;
    const char *sysroot;
    uint64_t    max_total;
    uint64_t    total_written;
} ar_extract_ctx_t;

static runepkg_matter_status_t ar_extract_member_cb(
    const runepkg_ar_member_t *member,
    runepkg_stream_t          *member_stream,
    void                      *user_ctx
) {
    ar_extract_ctx_t *ectx = (ar_extract_ctx_t *)user_ctx;
    char dst_path[PATH_MAX];
    char norm_dst[PATH_MAX];
    int fd;
    int n;
    runepkg_stream_t out_s;
    runepkg_raw_fd_ctx_t out_ctx;
    uint64_t copied = 0;
    runepkg_matter_status_t st;

    if (!member || !member_stream || !ectx) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    /* Reject path separators in ar member names */
    if (member->name[0] == '\0' || strchr(member->name, '/') != NULL ||
        strcmp(member->name, ".") == 0 || strcmp(member->name, "..") == 0) {
        return RUNEPKG_MATTER_ERR_BOUNDARY;
    }

    if (ectx->max_total > 0 && member->size > (ectx->max_total - ectx->total_written)) {
        return RUNEPKG_MATTER_ERR_LIMIT;
    }

    n = snprintf(dst_path, sizeof(dst_path), "%s/%s", ectx->out_dir, member->name);
    if (n < 0 || (size_t)n >= sizeof(dst_path)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }

    if (ectx->sysroot && ectx->sysroot[0] != '\0') {
        st = runepkg_truematter_assert_jail(ectx->sysroot, dst_path, NULL, norm_dst, sizeof(norm_dst));
    } else {
        st = runepkg_truematter_normalize_lexical(dst_path, 1, norm_dst, sizeof(norm_dst));
    }
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    fd = open(norm_dst, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)0644);
    if (fd < 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    runepkg_rawmatter_init_fd_stream(&out_s, &out_ctx, fd, 1, member->size);
    st = runepkg_rawmatter_copy_stream(member_stream, &out_s, member->size, &copied);
    runepkg_rawmatter_close(&out_s);

    if (st == RUNEPKG_MATTER_OK) {
        ectx->total_written += copied;
    }
    return st;
}

runepkg_matter_status_t runepkg_darkmatter_extract_file(
    const char *ar_path,
    const char *out_dir,
    const char *sysroot,
    uint64_t    max_total_bytes
) {
    int fd;
    runepkg_stream_t in_s;
    runepkg_raw_fd_ctx_t in_ctx;
    runepkg_mkdir_opts_t mk;
    ar_extract_ctx_t ectx;
    runepkg_matter_status_t st;

    if (!ar_path || !out_dir) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    memset(&mk, 0, sizeof(mk));
    mk.parents = 1;
    mk.mode    = (mode_t)0755;
    mk.sysroot = sysroot;
    st = runepkg_neomatter_mkdir(&mk, out_dir);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    fd = open(ar_path, O_RDONLY);
    if (fd < 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    runepkg_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, 1, 0);
    ectx.out_dir       = out_dir;
    ectx.sysroot       = sysroot;
    ectx.max_total     = max_total_bytes;
    ectx.total_written = 0;

    st = runepkg_darkmatter_iterate(&in_s, ar_extract_member_cb, &ectx);
    runepkg_rawmatter_close(&in_s);
    return st;
}

/* ============================================================================
 * Debian ar Creator Implementation
 * ========================================================================== */

#include <libgen.h>

runepkg_matter_status_t runepkg_darkmatter_create_ar(
    const char *out_ar_path,
    const char *member_paths[],
    int         member_count
) {
    int out_fd;
    runepkg_stream_t out_s;
    runepkg_raw_fd_ctx_t out_ctx;
    runepkg_matter_status_t status;
    int i;

    if (!out_ar_path || !member_paths || member_count <= 0) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    out_fd = open(out_ar_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) return runepkg_matter_errno_to_status(errno);

    runepkg_rawmatter_init_fd_stream(&out_s, &out_ctx, out_fd, 1, 0);

    status = runepkg_rawmatter_write_all(&out_s, AR_GLOBAL_MAGIC, AR_GLOBAL_MAGIC_LEN);
    if (status != RUNEPKG_MATTER_OK) {
        runepkg_rawmatter_close(&out_s);
        return status;
    }

    for (i = 0; i < member_count; i++) {
        const char *mpath = member_paths[i];
        char *mname;
        char path_copy[PATH_MAX];
        struct stat st;
        char hdr[64];
        int in_fd;
        unsigned char buf[16384];
        uint64_t remaining;

        if (!mpath || lstat(mpath, &st) != 0 || !S_ISREG(st.st_mode)) {
            runepkg_rawmatter_close(&out_s);
            return RUNEPKG_MATTER_ERR_IO;
        }

        strncpy(path_copy, mpath, sizeof(path_copy) - 1);
        path_copy[sizeof(path_copy) - 1] = '\0';
        mname = basename(path_copy);

        memset(hdr, ' ', sizeof(hdr));
        snprintf(hdr, sizeof(hdr),
                 "%-16s%-12ld%-6u%-6u%-8o%-10lu`\n",
                 mname,
                 (long)st.st_mtime,
                 0,
                 0,
                 (unsigned int)(st.st_mode & 07777),
                 (unsigned long)st.st_size);

        hdr[58] = '`';
        hdr[59] = '\n';

        status = runepkg_rawmatter_write_all(&out_s, hdr, 60);
        if (status != RUNEPKG_MATTER_OK) {
            runepkg_rawmatter_close(&out_s);
            return status;
        }

        in_fd = open(mpath, O_RDONLY);
        if (in_fd < 0) {
            runepkg_rawmatter_close(&out_s);
            return RUNEPKG_MATTER_ERR_IO;
        }

        remaining = (uint64_t)st.st_size;
        while (remaining > 0) {
            size_t want = (remaining > sizeof(buf)) ? sizeof(buf) : (size_t)remaining;
            ssize_t got = read(in_fd, buf, want);
            if (got <= 0) {
                close(in_fd);
                runepkg_rawmatter_close(&out_s);
                return RUNEPKG_MATTER_ERR_IO;
            }
            status = runepkg_rawmatter_write_all(&out_s, buf, (size_t)got);
            if (status != RUNEPKG_MATTER_OK) {
                close(in_fd);
                runepkg_rawmatter_close(&out_s);
                return status;
            }
            remaining -= (size_t)got;
        }
        close(in_fd);

        if (st.st_size & 1) {
            unsigned char pad = '\n';
            status = runepkg_rawmatter_write_all(&out_s, &pad, 1);
            if (status != RUNEPKG_MATTER_OK) {
                runepkg_rawmatter_close(&out_s);
                return status;
            }
        }
    }

    runepkg_rawmatter_close(&out_s);
    return RUNEPKG_MATTER_OK;
}
