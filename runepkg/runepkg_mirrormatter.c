/******************************************************************************
- Filename:    runepkg_mirrormatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 symlink() and link() creation with sysroot jail enforcement
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_mirrormatter.h"
#include "runepkg_truematter.h"

runepkg_matter_status_t runepkg_mirrormatter_link(
    const runepkg_ln_opts_t *opts,
    const char              *target_path,
    const char              *link_path
) {
    char norm_link[PATH_MAX];
    char norm_target[PATH_MAX];
    struct stat st_info;
    int is_sym;
    int is_force;
    runepkg_matter_status_t mstat;

    if (!target_path || target_path[0] == '\0' || !link_path || link_path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    is_sym   = (opts && opts->symbolic) ? 1 : 0;
    is_force = (opts && opts->force) ? 1 : 0;

    if (opts && opts->sysroot && opts->sysroot[0] != '\0') {
        if (is_sym) {
            mstat = runepkg_truematter_assert_jail(opts->sysroot, link_path, target_path, norm_link, sizeof(norm_link));
            if (mstat != RUNEPKG_MATTER_OK) {
                return mstat;
            }
        } else {
            mstat = runepkg_truematter_assert_jail(opts->sysroot, link_path, NULL, norm_link, sizeof(norm_link));
            if (mstat != RUNEPKG_MATTER_OK) {
                return mstat;
            }
            mstat = runepkg_truematter_assert_jail(opts->sysroot, target_path, NULL, norm_target, sizeof(norm_target));
            if (mstat != RUNEPKG_MATTER_OK) {
                return mstat;
            }
        }
    } else {
        mstat = runepkg_truematter_normalize_lexical(link_path, 1, norm_link, sizeof(norm_link));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
        if (!is_sym) {
            mstat = runepkg_truematter_normalize_lexical(target_path, 1, norm_target, sizeof(norm_target));
            if (mstat != RUNEPKG_MATTER_OK) {
                return mstat;
            }
        }
    }

    if (lstat(norm_link, &st_info) == 0) {
        if (!is_force) {
            return RUNEPKG_MATTER_ERR_EXISTS;
        }
        if (S_ISDIR(st_info.st_mode)) {
            return RUNEPKG_MATTER_ERR_ISDIR;
        }
        if (unlink(norm_link) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    if (is_sym) {
        if (symlink(target_path, norm_link) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
        if (opts && opts->journal_fn) {
            opts->journal_fn(opts->journal_ctx, "ln -s", norm_link);
        }
    } else {
        if (link(norm_target, norm_link) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
        if (opts && opts->journal_fn) {
            opts->journal_fn(opts->journal_ctx, "ln", norm_link);
        }
    }

    return RUNEPKG_MATTER_OK;
}
