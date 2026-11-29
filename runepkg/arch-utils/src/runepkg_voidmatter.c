/******************************************************************************
- Filename:    runepkg_voidmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 non-symlink-following recursive file/directory purging with jail and root guards
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_truematter.h"
#include "runepkg_voidmatter.h"

static runepkg_matter_status_t void_remove_inner(
    const runepkg_rm_opts_t *opts,
    const char              *norm_path
) {
    struct stat st_info;
    DIR *dp;
    struct dirent *ent;
    runepkg_matter_status_t mstat;

    if (lstat(norm_path, &st_info) != 0) {
        if (errno == ENOENT && opts && opts->force) {
            return RUNEPKG_MATTER_OK;
        }
        return runepkg_matter_errno_to_status(errno);
    }

    /* Non-directories (including symlinks to directories!) are unlinked directly */
    if (!S_ISDIR(st_info.st_mode)) {
        if (unlink(norm_path) != 0) {
            if (errno == ENOENT && opts && opts->force) {
                return RUNEPKG_MATTER_OK;
            }
            return runepkg_matter_errno_to_status(errno);
        }
        if (opts && opts->journal_fn) {
            opts->journal_fn(opts->journal_ctx, "unlink", norm_path);
        }
        return RUNEPKG_MATTER_OK;
    }

    if (!opts || !opts->recursive) {
        return RUNEPKG_MATTER_ERR_ISDIR;
    }

    dp = opendir(norm_path);
    if (!dp) {
        return runepkg_matter_errno_to_status(errno);
    }

    mstat = RUNEPKG_MATTER_OK;
    while ((ent = readdir(dp)) != NULL) {
        char child[PATH_MAX];
        int n;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        n = snprintf(child, sizeof(child), "%s/%s", norm_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            mstat = RUNEPKG_MATTER_ERR_OVERFLOW;
            break;
        }
        mstat = void_remove_inner(opts, child);
        if (mstat != RUNEPKG_MATTER_OK) {
            break;
        }
    }

    closedir(dp);
    if (mstat != RUNEPKG_MATTER_OK) {
        return mstat;
    }

    if (rmdir(norm_path) != 0) {
        if (errno == ENOENT && opts->force) {
            return RUNEPKG_MATTER_OK;
        }
        return runepkg_matter_errno_to_status(errno);
    }

    if (opts->journal_fn) {
        opts->journal_fn(opts->journal_ctx, "rmdir", norm_path);
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_voidmatter_remove(
    const runepkg_rm_opts_t *opts,
    const char              *path
) {
    char norm_path[PATH_MAX];
    char norm_root[PATH_MAX];
    runepkg_matter_status_t mstat;

    if (!path || path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (opts && opts->sysroot && opts->sysroot[0] != '\0') {
        mstat = runepkg_truematter_normalize_lexical(opts->sysroot, 1, norm_root, sizeof(norm_root));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
        mstat = runepkg_truematter_assert_jail(norm_root, path, NULL, norm_path, sizeof(norm_path));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
        if (strcmp(norm_path, norm_root) == 0) {
            return RUNEPKG_MATTER_ERR_BOUNDARY;
        }
    } else {
        mstat = runepkg_truematter_normalize_lexical(path, 1, norm_path, sizeof(norm_path));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
    }

    if (strcmp(norm_path, "/") == 0 ||
        strcmp(norm_path, ".") == 0 ||
        strcmp(norm_path, "..") == 0) {
        return RUNEPKG_MATTER_ERR_BOUNDARY;
    }

    return void_remove_inner(opts, norm_path);
}
