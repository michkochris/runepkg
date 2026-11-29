/******************************************************************************
- Filename:    runepkg_submatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 single-pass streaming USTAR/GNU/PAX tar parser and safe extractor
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_mirrormatter.h"
#include "runepkg_neomatter.h"
#include "runepkg_oddmatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_spinmatter.h"
#include "runepkg_submatter.h"
#include "runepkg_truematter.h"

#define TAR_BLOCK_SIZE   512
#define TAR_MAX_META_LEN (1024U * 1024U)

typedef struct {
    runepkg_stream_t *parent;
    uint64_t          remaining;
} tar_payload_ctx_t;

static ssize_t tar_payload_read(void *ctx, void *buf, size_t len) {
    tar_payload_ctx_t *pctx = (tar_payload_ctx_t *)ctx;
    size_t want;
    size_t got = 0;
    runepkg_matter_status_t st;

    if (!pctx || !pctx->parent) {
        errno = EINVAL;
        return -1;
    }
    if (pctx->remaining == 0 || len == 0) {
        return 0;
    }

    want = ((uint64_t)len > pctx->remaining) ? (size_t)pctx->remaining : len;
    st = runepkg_rawmatter_read(pctx->parent, buf, want, &got);
    if (st != RUNEPKG_MATTER_OK) {
        errno = (pctx->parent->last_errno != 0) ? pctx->parent->last_errno : EIO;
        return -1;
    }
    pctx->remaining -= (uint64_t)got;
    return (ssize_t)got;
}

static int tar_is_zero_block(const unsigned char *blk) {
    size_t i;
    for (i = 0; i < TAR_BLOCK_SIZE; i++) {
        if (blk[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static int tar_parse_num(const unsigned char *field, size_t len, uint64_t *out_val) {
    size_t i = 0;
    uint64_t val = 0;

    if (!field || len == 0 || !out_val) {
        return -1;
    }

    /* GNU base-256 binary encoding */
    if ((field[0] & 0x80U) != 0) {
        val = (uint64_t)(field[0] & 0x7FU);
        for (i = 1; i < len; i++) {
            val = (val << 8) | (uint64_t)field[i];
        }
        *out_val = val;
        return 0;
    }

    while (i < len && (field[i] == ' ' || field[i] == '\0')) {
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

static int tar_verify_checksum(const unsigned char *hdr) {
    uint64_t expected = 0;
    unsigned long unsigned_sum = 0;
    long signed_sum = 0;
    size_t i;

    if (tar_parse_num(hdr + 148, 8, &expected) != 0) {
        return 0;
    }

    for (i = 0; i < TAR_BLOCK_SIZE; i++) {
        unsigned char c = (i >= 148 && i < 156) ? (unsigned char)' ' : hdr[i];
        unsigned_sum += (unsigned long)c;
        signed_sum   += (long)(signed char)c;
    }

    return ((uint64_t)unsigned_sum == expected ||
            (signed_sum >= 0 && (uint64_t)signed_sum == expected));
}

static runepkg_matter_status_t tar_drain(runepkg_stream_t *stream, uint64_t count) {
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

static void tar_copy_cstr(char *dst, size_t dst_sz, const unsigned char *src, size_t max_len) {
    size_t n = 0;
    while (n < max_len && src[n] != '\0') {
        n++;
    }
    if (n >= dst_sz) {
        n = dst_sz - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void tar_strip_leading_dot(char *path) {
    while (path[0] == '.' && path[1] == '/') {
        memmove(path, path + 2, strlen(path + 2) + 1);
    }
}

runepkg_matter_status_t runepkg_submatter_iterate(
    runepkg_stream_t         *tar_stream,
    const runepkg_tar_opts_t *opts,
    runepkg_tar_entry_cb      cb,
    void                     *user_ctx
) {
    unsigned char hdr[TAR_BLOCK_SIZE];
    runepkg_oddmatter_state_t odd_state;
    uint64_t total_bytes = 0;
    int zero_blocks = 0;
    runepkg_matter_status_t st;

    if (!tar_stream || !cb) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    runepkg_oddmatter_init(&odd_state);

    for (;;) {
        size_t got = 0;
        char typeflag;
        uint64_t mode_u = 0;
        uint64_t uid_u = 0;
        uint64_t gid_u = 0;
        uint64_t size_u = 0;
        uint64_t mtime_u = 0;
        uint64_t devmaj_u = 0;
        uint64_t devmin_u = 0;
        uint64_t pad_bytes = 0;
        runepkg_entry_t entry;
        char name_part[101];
        char prefix_part[156];

        st = runepkg_rawmatter_read(tar_stream, hdr, 1, &got);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        if (got == 0) {
            break; /* Clean EOF */
        }
        st = runepkg_rawmatter_read_exact(tar_stream, hdr + 1, TAR_BLOCK_SIZE - 1);
        if (st != RUNEPKG_MATTER_OK) {
            return RUNEPKG_MATTER_ERR_CORRUPT;
        }

        if (tar_is_zero_block(hdr)) {
            zero_blocks++;
            if (zero_blocks >= 2) {
                break;
            }
            continue;
        }
        zero_blocks = 0;

        if (!tar_verify_checksum(hdr)) {
            return RUNEPKG_MATTER_ERR_CORRUPT;
        }

        if (tar_parse_num(hdr + 100, 8,  &mode_u)  != 0 ||
            tar_parse_num(hdr + 108, 8,  &uid_u)   != 0 ||
            tar_parse_num(hdr + 116, 8,  &gid_u)   != 0 ||
            tar_parse_num(hdr + 124, 12, &size_u)  != 0 ||
            tar_parse_num(hdr + 136, 12, &mtime_u) != 0) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }

        typeflag = (char)hdr[156];
        pad_bytes = (TAR_BLOCK_SIZE - (size_u % TAR_BLOCK_SIZE)) % TAR_BLOCK_SIZE;

        /* Handle GNU 'L'/'K' and PAX 'x'/'g' extended metadata records via oddmatter */
        if (typeflag == 'L' || typeflag == 'K' || typeflag == 'x' || typeflag == 'g') {
            unsigned char *meta_buf;
            if (size_u > TAR_MAX_META_LEN) {
                return RUNEPKG_MATTER_ERR_LIMIT;
            }
            meta_buf = (unsigned char *)malloc((size_t)size_u + 1);
            if (!meta_buf) {
                return RUNEPKG_MATTER_ERR_NOMEM;
            }
            st = runepkg_rawmatter_read_exact(tar_stream, meta_buf, (size_t)size_u);
            if (st == RUNEPKG_MATTER_OK && pad_bytes > 0) {
                st = tar_drain(tar_stream, pad_bytes);
            }
            if (st == RUNEPKG_MATTER_OK) {
                meta_buf[size_u] = '\0';
                if (typeflag == 'x' || typeflag == 'g') {
                    st = runepkg_oddmatter_parse_pax(&odd_state, (typeflag == 'g'), meta_buf, (size_t)size_u);
                } else {
                    st = runepkg_oddmatter_parse_gnu_long(&odd_state, typeflag, meta_buf, (size_t)size_u);
                }
            }
            free(meta_buf);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            continue;
        }

        memset(&entry, 0, sizeof(entry));
        tar_copy_cstr(name_part, sizeof(name_part), hdr, 100);
        tar_copy_cstr(entry.linkname, sizeof(entry.linkname), hdr + 157, 100);

        if (memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345] != '\0') {
            int n;
            tar_copy_cstr(prefix_part, sizeof(prefix_part), hdr + 345, 155);
            n = snprintf(entry.path, sizeof(entry.path), "%s/%s", prefix_part, name_part);
            if (n < 0 || (size_t)n >= sizeof(entry.path)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
        } else {
            strcpy(entry.path, name_part);
        }

        entry.mode      = (mode_t)(mode_u & 07777U);
        entry.uid       = (uid_t)uid_u;
        entry.gid       = (gid_t)gid_u;
        entry.size      = size_u;
        entry.mtime_sec = (long)mtime_u;

        if (memcmp(hdr + 257, "ustar", 5) == 0) {
            if (tar_parse_num(hdr + 329, 8, &devmaj_u) == 0) {
                entry.dev_major = (unsigned int)devmaj_u;
            }
            if (tar_parse_num(hdr + 337, 8, &devmin_u) == 0) {
                entry.dev_minor = (unsigned int)devmin_u;
            }
        }

        switch (typeflag) {
            case '0':
            case '\0': entry.type = RUNEPKG_ENTRY_REG;      break;
            case '1':  entry.type = RUNEPKG_ENTRY_HARDLINK; break;
            case '2':  entry.type = RUNEPKG_ENTRY_SYMLINK;  break;
            case '3':  entry.type = RUNEPKG_ENTRY_CHR;      break;
            case '4':  entry.type = RUNEPKG_ENTRY_BLK;      break;
            case '5':  entry.type = RUNEPKG_ENTRY_DIR;      break;
            case '6':  entry.type = RUNEPKG_ENTRY_FIFO;     break;
            default:   entry.type = RUNEPKG_ENTRY_REG;      break;
        }

        /* Apply any pending PAX / GNU longname overrides */
        runepkg_oddmatter_apply_and_reset(&odd_state, &entry);

        if (opts && opts->strip_leading_dot) {
            tar_strip_leading_dot(entry.path);
        }

        /* Recompute padding if PAX overrode entry.size */
        pad_bytes = (TAR_BLOCK_SIZE - (entry.size % TAR_BLOCK_SIZE)) % TAR_BLOCK_SIZE;

        if (opts && opts->max_entry_bytes > 0 && entry.size > opts->max_entry_bytes) {
            return RUNEPKG_MATTER_ERR_LIMIT;
        }
        if (opts && opts->max_total_bytes > 0 && entry.size > (opts->max_total_bytes - total_bytes)) {
            return RUNEPKG_MATTER_ERR_LIMIT;
        }
        total_bytes += entry.size;

        if (entry.type == RUNEPKG_ENTRY_REG && entry.size > 0) {
            tar_payload_ctx_t pctx;
            runepkg_stream_t pstream;

            pctx.parent    = tar_stream;
            pctx.remaining = entry.size;
            memset(&pstream, 0, sizeof(pstream));
            pstream.read_fn   = tar_payload_read;
            pstream.ctx       = &pctx;
            pstream.max_bytes = entry.size;

            st = cb(&entry, &pstream, user_ctx);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            if (pctx.remaining > 0) {
                st = tar_drain(tar_stream, pctx.remaining);
                if (st != RUNEPKG_MATTER_OK) {
                    return st;
                }
            }
        } else {
            st = cb(&entry, NULL, user_ctx);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            if (entry.size > 0) {
                st = tar_drain(tar_stream, entry.size);
                if (st != RUNEPKG_MATTER_OK) {
                    return st;
                }
            }
        }

        if (pad_bytes > 0) {
            st = tar_drain(tar_stream, pad_bytes);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
        }
    }

    return RUNEPKG_MATTER_OK;
}

typedef struct {
    const char *dst_dir;
    const char *jail_root;
    int         preserve_owners;
} tar_extract_ctx_t;

static void sub_dirname(const char *path, char *out, size_t out_sz) {
    const char *slash = strrchr(path, '/');
    size_t len;
    if (!slash) {
        out[0] = '.';
        out[1] = '\0';
        return;
    }
    if (slash == path) {
        out[0] = '/';
        out[1] = '\0';
        return;
    }
    len = (size_t)(slash - path);
    if (len >= out_sz) {
        len = out_sz - 1;
    }
    memcpy(out, path, len);
    out[len] = '\0';
}

static runepkg_matter_status_t sub_extract_cb(
    const runepkg_entry_t *entry,
    runepkg_stream_t      *payload_stream,
    void                  *user_ctx
) {
    tar_extract_ctx_t *ectx = (tar_extract_ctx_t *)user_ctx;
    char full_path[PATH_MAX];
    char norm_dst[PATH_MAX];
    char parent_dir[PATH_MAX];
    const char *rel_path;
    int n;
    runepkg_mkdir_opts_t mk;
    runepkg_matter_status_t st;

    if (!entry || !ectx) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    rel_path = entry->path;
    while (rel_path[0] == '/') {
        rel_path++;
    }
    if (rel_path[0] == '\0' || strcmp(rel_path, ".") == 0) {
        return RUNEPKG_MATTER_OK;
    }

    n = snprintf(full_path, sizeof(full_path), "%s/%s", ectx->dst_dir, rel_path);
    if (n < 0 || (size_t)n >= sizeof(full_path)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }

    st = runepkg_truematter_assert_jail(
        ectx->jail_root,
        full_path,
        (entry->type == RUNEPKG_ENTRY_SYMLINK) ? entry->linkname : NULL,
        norm_dst,
        sizeof(norm_dst)
    );
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    memset(&mk, 0, sizeof(mk));
    mk.parents = 1;
    mk.mode    = (mode_t)0755;
    mk.sysroot = ectx->jail_root;

    if (entry->type == RUNEPKG_ENTRY_DIR) {
        mk.mode = (entry->mode != 0) ? entry->mode : (mode_t)0755;
        return runepkg_neomatter_mkdir(&mk, norm_dst);
    }

    sub_dirname(norm_dst, parent_dir, sizeof(parent_dir));
    st = runepkg_neomatter_mkdir(&mk, parent_dir);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    if (entry->type == RUNEPKG_ENTRY_SYMLINK) {
        runepkg_ln_opts_t ln_o;
        memset(&ln_o, 0, sizeof(ln_o));
        ln_o.symbolic = 1;
        ln_o.force    = 1;
        ln_o.sysroot  = ectx->jail_root;
        return runepkg_mirrormatter_link(&ln_o, entry->linkname, norm_dst);
    }

    if (entry->type == RUNEPKG_ENTRY_HARDLINK) {
        char link_target[PATH_MAX];
        const char *rel_target = entry->linkname;
        runepkg_ln_opts_t ln_o;
        while (rel_target[0] == '.' && rel_target[1] == '/') {
            rel_target += 2;
        }
        while (rel_target[0] == '/') {
            rel_target++;
        }
        n = snprintf(link_target, sizeof(link_target), "%s/%s", ectx->dst_dir, rel_target);
        if (n < 0 || (size_t)n >= sizeof(link_target)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memset(&ln_o, 0, sizeof(ln_o));
        ln_o.symbolic = 0;
        ln_o.force    = 1;
        ln_o.sysroot  = ectx->jail_root;
        return runepkg_mirrormatter_link(&ln_o, link_target, norm_dst);
    }

    if (entry->type == RUNEPKG_ENTRY_REG) {
        char stage_path[PATH_MAX];
        int fd;
        runepkg_stream_t out_s;
        runepkg_raw_fd_ctx_t out_ctx;
        runepkg_chmod_opts_t chm_o;
        runepkg_touch_opts_t tch_o;

        n = snprintf(stage_path, sizeof(stage_path), "%s.runepkg.tmp.%ld", norm_dst, (long)getpid());
        if (n < 0 || (size_t)n >= sizeof(stage_path)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }

        fd = open(stage_path, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)0600);
        if (fd < 0) {
            return runepkg_matter_errno_to_status(errno);
        }

        runepkg_rawmatter_init_fd_stream(&out_s, &out_ctx, fd, 1, entry->size);
        st = RUNEPKG_MATTER_OK;
        if (payload_stream && entry->size > 0) {
            st = runepkg_rawmatter_copy_stream(payload_stream, &out_s, entry->size, NULL);
        }
        if (runepkg_rawmatter_close(&out_s) != RUNEPKG_MATTER_OK && st == RUNEPKG_MATTER_OK) {
            st = RUNEPKG_MATTER_ERR_IO;
        }
        if (st != RUNEPKG_MATTER_OK) {
            unlink(stage_path);
            return st;
        }

        if (rename(stage_path, norm_dst) != 0) {
            int saved = errno;
            unlink(stage_path);
            return runepkg_matter_errno_to_status(saved);
        }

        memset(&chm_o, 0, sizeof(chm_o));
        chm_o.mode    = (entry->mode != 0) ? entry->mode : (mode_t)0644;
        chm_o.sysroot = ectx->jail_root;
        (void)runepkg_spinmatter_chmod(&chm_o, norm_dst);

        if (ectx->preserve_owners) {
            runepkg_chown_opts_t cho;
            memset(&cho, 0, sizeof(cho));
            cho.uid      = entry->uid;
            cho.gid      = entry->gid;
            cho.no_deref = 1;
            cho.sysroot  = ectx->jail_root;
            (void)runepkg_spinmatter_chown(&cho, norm_dst);
        }

        if (entry->mtime_sec > 0) {
            memset(&tch_o, 0, sizeof(tch_o));
            tch_o.use_explicit = 1;
            tch_o.atime_sec    = entry->mtime_sec;
            tch_o.atime_nsec   = entry->mtime_nsec;
            tch_o.mtime_sec    = entry->mtime_sec;
            tch_o.mtime_nsec   = entry->mtime_nsec;
            tch_o.sysroot      = ectx->jail_root;
            (void)runepkg_spinmatter_touch(&tch_o, norm_dst);
        }
        return RUNEPKG_MATTER_OK;
    }

    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_submatter_extract_to_dir(
    runepkg_stream_t         *tar_stream,
    const char               *dst_dir,
    const runepkg_tar_opts_t *opts,
    int                       preserve_owners
) {
    char norm_dir[PATH_MAX];
    runepkg_mkdir_opts_t mk;
    runepkg_tar_opts_t eff_opts;
    tar_extract_ctx_t ectx;
    runepkg_matter_status_t st;

    if (!tar_stream || !dst_dir || dst_dir[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    memset(&eff_opts, 0, sizeof(eff_opts));
    if (opts) {
        eff_opts = *opts;
    } else {
        eff_opts.strip_leading_dot = 1;
    }

    if (eff_opts.sysroot && eff_opts.sysroot[0] != '\0') {
        st = runepkg_truematter_assert_jail(eff_opts.sysroot, dst_dir, NULL, norm_dir, sizeof(norm_dir));
    } else {
        st = runepkg_truematter_normalize_lexical(dst_dir, 1, norm_dir, sizeof(norm_dir));
    }
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    memset(&mk, 0, sizeof(mk));
    mk.parents = 1;
    mk.mode    = (mode_t)0755;
    mk.sysroot = eff_opts.sysroot;
    st = runepkg_neomatter_mkdir(&mk, norm_dir);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    ectx.dst_dir         = norm_dir;
    ectx.jail_root       = (eff_opts.sysroot && eff_opts.sysroot[0] != '\0') ? eff_opts.sysroot : norm_dir;
    ectx.preserve_owners = preserve_owners;

    return runepkg_submatter_iterate(tar_stream, &eff_opts, sub_extract_cb, &ectx);
}

/* ============================================================================
 * Tar Writer Implementation
 * ========================================================================== */

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static void tar_format_octal(char *buf, size_t size, uint64_t val) {
    snprintf(buf, size, "%0*o", (int)(size - 1), (unsigned int)val);
}

static unsigned int tar_calc_checksum(const unsigned char *header) {
    unsigned int sum = 0;
    size_t i;
    for (i = 0; i < 512; i++) {
        if (i >= 148 && i < 156) {
            sum += ' ';
        } else {
            sum += header[i];
        }
    }
    return sum;
}

static runepkg_matter_status_t tar_write_gnu_long(
    runepkg_stream_t *out_stream,
    char              typeflag,
    const char       *str
) {
    unsigned char header[512];
    unsigned char pad[512];
    size_t str_len = strlen(str);
    size_t payload_size = str_len + 1;
    size_t pad_size;
    unsigned int chksum;
    runepkg_matter_status_t status;

    memset(header, 0, sizeof(header));
    memcpy(header + 0, "././@LongLink", 13);
    tar_format_octal((char *)header + 100, 8, 0);
    tar_format_octal((char *)header + 108, 8, 0);
    tar_format_octal((char *)header + 116, 8, 0);
    tar_format_octal((char *)header + 124, 12, payload_size);
    tar_format_octal((char *)header + 136, 12, 0);
    memset(header + 148, ' ', 8);
    header[156] = typeflag;
    memcpy(header + 257, "ustar", 5);
    memcpy(header + 263, "00", 2);

    chksum = tar_calc_checksum(header);
    snprintf((char *)header + 148, 8, "%06o", chksum);
    header[154] = '\0';
    header[155] = ' ';

    status = runepkg_rawmatter_write_all(out_stream, header, 512);
    if (status != RUNEPKG_MATTER_OK) return status;

    status = runepkg_rawmatter_write_all(out_stream, (const unsigned char *)str, payload_size);
    if (status != RUNEPKG_MATTER_OK) return status;

    pad_size = (512 - (payload_size % 512)) % 512;
    if (pad_size > 0) {
        memset(pad, 0, pad_size);
        status = runepkg_rawmatter_write_all(out_stream, pad, pad_size);
        if (status != RUNEPKG_MATTER_OK) return status;
    }

    return RUNEPKG_MATTER_OK;
}

static runepkg_matter_status_t tar_write_entry(
    const char       *full_path,
    const char       *rel_path,
    runepkg_stream_t *out_stream
) {
    struct stat st;
    unsigned char header[512];
    char link_target[PATH_MAX];
    ssize_t ln_len = 0;
    uint64_t file_size = 0;
    char typeflag = '0';
    char name_buf[100];
    char prefix_buf[155];
    size_t rel_len;
    size_t prefix_len = 0;
    unsigned int chksum;
    int use_gnu_long_name = 0;
    int use_gnu_long_link = 0;
    runepkg_matter_status_t status;

    if (lstat(full_path, &st) != 0) {
        return RUNEPKG_MATTER_ERR_IO;
    }

    memset(header, 0, sizeof(header));
    memset(name_buf, 0, sizeof(name_buf));
    memset(prefix_buf, 0, sizeof(prefix_buf));

    rel_len = strlen(rel_path);

    if (S_ISDIR(st.st_mode)) {
        typeflag = '5';
        file_size = 0;
    } else if (S_ISLNK(st.st_mode)) {
        typeflag = '2';
        file_size = 0;
        ln_len = readlink(full_path, link_target, sizeof(link_target) - 1);
        if (ln_len < 0) return RUNEPKG_MATTER_ERR_IO;
        link_target[ln_len] = '\0';
        if (ln_len > 100) {
            use_gnu_long_link = 1;
        }
    } else if (S_ISREG(st.st_mode)) {
        typeflag = '0';
        file_size = (uint64_t)st.st_size;
    } else {
        return RUNEPKG_MATTER_OK;
    }

    if (rel_len <= 100) {
        memcpy(name_buf, rel_path, rel_len);
    } else {
        const char *slash = strrchr(rel_path, '/');
        if (slash && (size_t)(slash - rel_path) <= 155 && (rel_len - (size_t)(slash - rel_path) - 1) <= 100) {
            prefix_len = (size_t)(slash - rel_path);
            memcpy(prefix_buf, rel_path, prefix_len);
            memcpy(name_buf, slash + 1, rel_len - prefix_len - 1);
        } else {
            use_gnu_long_name = 1;
            memcpy(name_buf, rel_path, (rel_len > 100) ? 100 : rel_len);
        }
    }

    if (use_gnu_long_name) {
        status = tar_write_gnu_long(out_stream, 'L', rel_path);
        if (status != RUNEPKG_MATTER_OK) return status;
    }

    if (use_gnu_long_link) {
        status = tar_write_gnu_long(out_stream, 'K', link_target);
        if (status != RUNEPKG_MATTER_OK) return status;
    }

    memcpy(header + 0, name_buf, strnlen(name_buf, 100));
    tar_format_octal((char *)header + 100, 8, st.st_mode & 07777);
    tar_format_octal((char *)header + 108, 8, 0);
    tar_format_octal((char *)header + 116, 8, 0);
    tar_format_octal((char *)header + 124, 12, file_size);
    tar_format_octal((char *)header + 136, 12, st.st_mtime);
    memset(header + 148, ' ', 8);
    header[156] = typeflag;
    if (typeflag == '2') {
        size_t copy_ln = (ln_len > 100) ? 100 : (size_t)ln_len;
        memcpy(header + 157, link_target, copy_ln);
    }
    memcpy(header + 257, "ustar", 6);
    memcpy(header + 263, "00", 2);
    memcpy(header + 265, "root", 4);
    memcpy(header + 297, "root", 4);
    memcpy(header + 345, prefix_buf, strnlen(prefix_buf, 155));

    chksum = tar_calc_checksum(header);
    snprintf((char *)header + 148, 8, "%06o", chksum);
    header[154] = '\0';
    header[155] = ' ';

    status = runepkg_rawmatter_write_all(out_stream, header, 512);
    if (status != RUNEPKG_MATTER_OK) return status;

    if (typeflag == '0' && file_size > 0) {
        int fd = open(full_path, O_RDONLY);
        unsigned char buf[16384];
        uint64_t remaining = file_size;
        size_t pad;

        if (fd < 0) return RUNEPKG_MATTER_ERR_IO;

        while (remaining > 0) {
            size_t want = (remaining > sizeof(buf)) ? sizeof(buf) : (size_t)remaining;
            ssize_t got = read(fd, buf, want);
            if (got <= 0) {
                close(fd);
                return RUNEPKG_MATTER_ERR_IO;
            }
            status = runepkg_rawmatter_write_all(out_stream, buf, (size_t)got);
            if (status != RUNEPKG_MATTER_OK) {
                close(fd);
                return status;
            }
            remaining -= (size_t)got;
        }
        close(fd);

        pad = (size_t)((512 - (file_size % 512)) % 512);
        if (pad > 0) {
            unsigned char zeropad[512];
            memset(zeropad, 0, pad);
            status = runepkg_rawmatter_write_all(out_stream, zeropad, pad);
            if (status != RUNEPKG_MATTER_OK) return status;
        }
    }

    return RUNEPKG_MATTER_OK;
}

static runepkg_matter_status_t tar_walk_dir(
    const char       *base_dir,
    const char       *sub_path,
    runepkg_stream_t *out_stream
) {
    char current_full[PATH_MAX * 2];
    DIR *d;
    struct dirent *de;
    runepkg_matter_status_t status;

    if (sub_path && sub_path[0] != '\0') {
        snprintf(current_full, sizeof(current_full), "%s/%s", base_dir, sub_path);
    } else {
        snprintf(current_full, sizeof(current_full), "%s", base_dir);
    }

    d = opendir(current_full);
    if (!d) return RUNEPKG_MATTER_ERR_IO;

    while ((de = readdir(d)) != NULL) {
        char child_rel[PATH_MAX * 2];
        char child_full[PATH_MAX * 2];
        char dir_rel[PATH_MAX * 2];
        struct stat st;

        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;

        if (sub_path && sub_path[0] != '\0') {
            size_t sub_len = strlen(sub_path);
            size_t name_len = strlen(de->d_name);
            if (sub_len + 1 + name_len >= sizeof(child_rel)) {
                closedir(d);
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(child_rel, sub_path, sub_len);
            child_rel[sub_len] = '/';
            memcpy(child_rel + sub_len + 1, de->d_name, name_len + 1);
        } else {
            size_t name_len = strlen(de->d_name);
            if (name_len >= sizeof(child_rel)) {
                closedir(d);
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(child_rel, de->d_name, name_len + 1);
        }

        {
            size_t base_len = strlen(base_dir);
            size_t crel_len = strlen(child_rel);
            if (base_len + 1 + crel_len >= sizeof(child_full)) {
                closedir(d);
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(child_full, base_dir, base_len);
            child_full[base_len] = '/';
            memcpy(child_full + base_len + 1, child_rel, crel_len + 1);
        }

        if (lstat(child_full, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            size_t crel_len = strlen(child_rel);
            if (crel_len + 2 >= sizeof(dir_rel)) {
                closedir(d);
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(dir_rel, child_rel, crel_len);
            dir_rel[crel_len] = '/';
            dir_rel[crel_len + 1] = '\0';

            status = tar_write_entry(child_full, dir_rel, out_stream);
            if (status != RUNEPKG_MATTER_OK) {
                closedir(d);
                return status;
            }
            status = tar_walk_dir(base_dir, child_rel, out_stream);
            if (status != RUNEPKG_MATTER_OK) {
                closedir(d);
                return status;
            }
        } else {
            status = tar_write_entry(child_full, child_rel, out_stream);
            if (status != RUNEPKG_MATTER_OK) {
                closedir(d);
                return status;
            }
        }
    }
    closedir(d);
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_submatter_create_tar(
    const char               *src_dir,
    runepkg_stream_t         *out_stream,
    const runepkg_tar_opts_t *opts
) {
    runepkg_matter_status_t status;
    unsigned char zero_blocks[1024];
    (void)opts;

    if (!src_dir || !out_stream) return RUNEPKG_MATTER_ERR_INVAL;

    status = tar_walk_dir(src_dir, "", out_stream);
    if (status != RUNEPKG_MATTER_OK) return status;

    memset(zero_blocks, 0, sizeof(zero_blocks));
    return runepkg_rawmatter_write_all(out_stream, zero_blocks, sizeof(zero_blocks));
}
