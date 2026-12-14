/******************************************************************************
- Filename:    runepkg_neomatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 recursive directory creation, chunked file cloning, tree copy, and atomic rename staging
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "runepkg_neomatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_truematter.h"

runepkg_matter_status_t runepkg_neomatter_mkdir(
    const runepkg_mkdir_opts_t *opts,
    const char                 *path
) {
    char norm_path[PATH_MAX];
    char cur[PATH_MAX];
    mode_t eff_mode;
    int do_parents;
    size_t len;
    size_t i;
    struct stat st_info;
    runepkg_matter_status_t mstat;

    if (!path || path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    eff_mode = (opts && opts->mode != 0) ? opts->mode : (mode_t)0755;
    do_parents = (opts && opts->parents) ? 1 : 0;

    if (opts && opts->sysroot && opts->sysroot[0] != '\0') {
        mstat = runepkg_truematter_assert_jail(opts->sysroot, path, NULL, norm_path, sizeof(norm_path));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    } else {
        mstat = runepkg_truematter_normalize_lexical(path, 1, norm_path, sizeof(norm_path));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    }

    if (!do_parents) {
        if (mkdir(norm_path, eff_mode) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
        if (opts && opts->journal_fn) {
            opts->journal_fn(opts->journal_ctx, "mkdir", norm_path);
        }
        return RUNEPKG_MATTER_OK;
    }

    len = strlen(norm_path);
    if (len >= sizeof(cur)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    memcpy(cur, norm_path, len + 1);

    for (i = 1; i <= len; i++) {
        if (cur[i] == '/' || cur[i] == '\0') {
            char saved = cur[i];
            cur[i] = '\0';
            if (cur[0] != '\0' && strcmp(cur, "/") != 0) {
                if (mkdir(cur, eff_mode) != 0) {
                    if (errno == EEXIST) {
                        if (stat(cur, &st_info) != 0 || !S_ISDIR(st_info.st_mode)) {
                            return RUNEPKG_MATTER_ERR_NOTDIR;
                        }
                    } else {
                        return runepkg_matter_errno_to_status(errno);
                    }
                } else if (opts && opts->journal_fn) {
                    opts->journal_fn(opts->journal_ctx, "mkdir", cur);
                }
            }
            cur[i] = saved;
        }
    }

    return RUNEPKG_MATTER_OK;
}

static runepkg_matter_status_t neo_copy_symlink(
    const runepkg_cp_opts_t *opts,
    const char              *src_path,
    const char              *dst_path
) {
    char link_buf[PATH_MAX];
    struct stat dst_st;
    runepkg_matter_status_t mstat;

    mstat = runepkg_truematter_readlink(src_path, link_buf, sizeof(link_buf));
    if (mstat != RUNEPKG_MATTER_OK) {
        return mstat;
    }

    if (opts && opts->sysroot && opts->sysroot[0] != '\0') {
        mstat = runepkg_truematter_assert_jail(opts->sysroot, dst_path, link_buf, NULL, 0);
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    }

    if (lstat(dst_path, &dst_st) == 0) {
        if (!opts || !opts->force) {
            return RUNEPKG_MATTER_ERR_EXISTS;
        }
        if (unlink(dst_path) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    if (symlink(link_buf, dst_path) != 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    if (opts && opts->journal_fn) {
        opts->journal_fn(opts->journal_ctx, "symlink", dst_path);
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_neomatter_copy_file(
    const runepkg_cp_opts_t *opts,
    const char              *src_path,
    const char              *dst_path
) {
    struct stat src_st;
    struct stat dst_st;
    char norm_dst[PATH_MAX];
    char stage_path[PATH_MAX];
    const char *write_target;
    int src_fd;
    int dst_fd;
    int use_atomic;
    int do_preserve;
    int do_force;
    uint64_t max_bytes;
    runepkg_stream_t src_stream;
    runepkg_stream_t dst_stream;
    runepkg_raw_fd_ctx_t src_ctx;
    runepkg_raw_fd_ctx_t dst_ctx;
    runepkg_matter_status_t mstat;
    int open_flags;

    if (!src_path || !dst_path || src_path[0] == '\0' || dst_path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    use_atomic  = (opts && opts->atomic) ? 1 : 0;
    do_preserve = (opts && opts->preserve) ? 1 : 0;
    do_force    = (opts && opts->force) ? 1 : 0;
    max_bytes   = opts ? opts->max_bytes : 0;

    if (opts && opts->sysroot && opts->sysroot[0] != '\0') {
        mstat = runepkg_truematter_assert_jail(opts->sysroot, dst_path, NULL, norm_dst, sizeof(norm_dst));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    } else {
        mstat = runepkg_truematter_normalize_lexical(dst_path, 1, norm_dst, sizeof(norm_dst));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    }

    if (do_preserve) {
        if (lstat(src_path, &src_st) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
        if (S_ISLNK(src_st.st_mode)) {
            return neo_copy_symlink(opts, src_path, norm_dst);
        }
    } else {
        if (stat(src_path, &src_st) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    if (S_ISDIR(src_st.st_mode)) {
        return RUNEPKG_MATTER_ERR_ISDIR;
    }

    if (!do_force && lstat(norm_dst, &dst_st) == 0) {
        return RUNEPKG_MATTER_ERR_EXISTS;
    }

    if (use_atomic) {
        int n = snprintf(stage_path, sizeof(stage_path), "%s.runepkg.tmp.%ld",
                         norm_dst, (long)getpid());
        if (n < 0 || (size_t)n >= sizeof(stage_path)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        write_target = stage_path;
        open_flags = O_WRONLY | O_CREAT | O_TRUNC;
    } else {
        write_target = norm_dst;
        open_flags = O_WRONLY | O_CREAT | O_TRUNC;
        if (!do_force) {
            open_flags |= O_EXCL;
        }
    }

    src_fd = open(src_path, O_RDONLY);
    if (src_fd < 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    dst_fd = open(write_target, open_flags, (mode_t)(src_st.st_mode & 0777));
    if (dst_fd < 0) {
        int saved_err = errno;
        close(src_fd);
        return runepkg_matter_errno_to_status(saved_err);
    }

    runepkg_rawmatter_init_fd_stream(&src_stream, &src_ctx, src_fd, 1, max_bytes);
    runepkg_rawmatter_init_fd_stream(&dst_stream, &dst_ctx, dst_fd, 1, max_bytes);

    mstat = runepkg_rawmatter_copy_stream(&src_stream, &dst_stream, max_bytes, NULL);

    if (mstat == RUNEPKG_MATTER_OK && do_preserve) {
        struct timespec times[2];
        if (fchmod(dst_fd, src_st.st_mode & 07777) != 0) {
            (void)0;
        }
        times[0].tv_sec  = src_st.st_atim.tv_sec;
        times[0].tv_nsec = src_st.st_atim.tv_nsec;
        times[1].tv_sec  = src_st.st_mtim.tv_sec;
        times[1].tv_nsec = src_st.st_mtim.tv_nsec;
        if (futimens(dst_fd, times) != 0) {
            (void)0;
        }
    }

    runepkg_rawmatter_close(&src_stream);
    if (runepkg_rawmatter_close(&dst_stream) != RUNEPKG_MATTER_OK && mstat == RUNEPKG_MATTER_OK) {
        mstat = RUNEPKG_MATTER_ERR_IO;
    }

    if (mstat != RUNEPKG_MATTER_OK) {
        if (use_atomic) {
            unlink(stage_path);
        }
        return mstat;
    }

    if (use_atomic) {
        if (rename(stage_path, norm_dst) != 0) {
            int saved_err = errno;
            unlink(stage_path);
            return runepkg_matter_errno_to_status(saved_err);
        }
    }

    if (opts && opts->journal_fn) {
        opts->journal_fn(opts->journal_ctx, "cp", norm_dst);
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_neomatter_copy_tree(
    const runepkg_cp_opts_t *opts,
    const char              *src_path,
    const char              *dst_path
) {
    struct stat src_st;
    DIR *dp;
    struct dirent *ent;
    runepkg_mkdir_opts_t mk_opts;
    runepkg_matter_status_t mstat;

    if (!src_path || !dst_path || src_path[0] == '\0' || dst_path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (lstat(src_path, &src_st) != 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    if (!S_ISDIR(src_st.st_mode)) {
        return runepkg_neomatter_copy_file(opts, src_path, dst_path);
    }

    if (!opts || !opts->recursive) {
        return RUNEPKG_MATTER_ERR_ISDIR;
    }

    memset(&mk_opts, 0, sizeof(mk_opts));
    mk_opts.mode        = (opts->preserve) ? (src_st.st_mode & 07777) : (mode_t)0755;
    mk_opts.parents     = 1;
    mk_opts.sysroot     = opts->sysroot;
    mk_opts.journal_fn  = opts->journal_fn;
    mk_opts.journal_ctx = opts->journal_ctx;

    mstat = runepkg_neomatter_mkdir(&mk_opts, dst_path);
    if (mstat != RUNEPKG_MATTER_OK) {
        return mstat;
    }

    dp = opendir(src_path);
    if (!dp) {
        return runepkg_matter_errno_to_status(errno);
    }

    mstat = RUNEPKG_MATTER_OK;
    while ((ent = readdir(dp)) != NULL) {
        char child_src[PATH_MAX];
        char child_dst[PATH_MAX];
        int n1;
        int n2;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        n1 = snprintf(child_src, sizeof(child_src), "%s/%s", src_path, ent->d_name);
        n2 = snprintf(child_dst, sizeof(child_dst), "%s/%s", dst_path, ent->d_name);
        if (n1 < 0 || (size_t)n1 >= sizeof(child_src) ||
            n2 < 0 || (size_t)n2 >= sizeof(child_dst)) {
            mstat = RUNEPKG_MATTER_ERR_OVERFLOW;
            break;
        }

        mstat = runepkg_neomatter_copy_tree(opts, child_src, child_dst);
        if (mstat != RUNEPKG_MATTER_OK) {
            break;
        }
    }

    closedir(dp);
    return mstat;
}
