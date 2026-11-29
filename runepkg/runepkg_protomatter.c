/******************************************************************************
- Filename:    runepkg_protomatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 bare-metal sysroot / chroot FHS bootstrapper with zero external binaries
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "runepkg_mirrormatter.h"
#include "runepkg_neomatter.h"
#include "runepkg_protomatter.h"
#include "runepkg_spinmatter.h"
#include "runepkg_truematter.h"

runepkg_matter_status_t runepkg_protomatter_bootstrap_rootfs(
    const char                 *target_root,
    const runepkg_proto_opts_t *opts
) {
    static const char *base_dirs[] = {
        "etc",
        "usr/bin",
        "usr/sbin",
        "usr/lib",
        "usr/include",
        "usr/share",
        "var/lib/dpkg/info",
        "var/lib/dpkg/updates",
        "var/cache",
        "var/log",
        "tmp",
        "dev",
        "proc",
        "sys",
        "run"
    };
    char norm_root[PATH_MAX];
    char path_buf[PATH_MAX];
    const char *deb_arch;
    const char *gnu_triplet;
    runepkg_mkdir_opts_t mk;
    runepkg_ln_opts_t ln_o;
    runepkg_chmod_opts_t chm_o;
    size_t i;
    int n;
    FILE *fp;
    runepkg_matter_status_t st;

    if (!target_root || target_root[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    deb_arch    = (opts && opts->deb_arch && opts->deb_arch[0] != '\0') ? opts->deb_arch : "amd64";
    gnu_triplet = (opts && opts->gnu_triplet && opts->gnu_triplet[0] != '\0') ? opts->gnu_triplet : "x86_64-linux-gnu";

    st = runepkg_truematter_normalize_lexical(target_root, 1, norm_root, sizeof(norm_root));
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    memset(&mk, 0, sizeof(mk));
    mk.parents = 1;
    mk.mode    = (mode_t)0755;
    st = runepkg_neomatter_mkdir(&mk, norm_root);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    mk.sysroot = norm_root;
    for (i = 0; i < sizeof(base_dirs) / sizeof(base_dirs[0]); i++) {
        n = snprintf(path_buf, sizeof(path_buf), "%s/%s", norm_root, base_dirs[i]);
        if (n < 0 || (size_t)n >= sizeof(path_buf)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        st = runepkg_neomatter_mkdir(&mk, path_buf);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
    }

    /* Multi-Arch library and include directories */
    n = snprintf(path_buf, sizeof(path_buf), "%s/usr/lib/%s", norm_root, gnu_triplet);
    if (n < 0 || (size_t)n >= sizeof(path_buf)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    st = runepkg_neomatter_mkdir(&mk, path_buf);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    n = snprintf(path_buf, sizeof(path_buf), "%s/usr/include/%s", norm_root, gnu_triplet);
    if (n < 0 || (size_t)n >= sizeof(path_buf)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    st = runepkg_neomatter_mkdir(&mk, path_buf);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    /* Sticky bit 1777 on /tmp */
    n = snprintf(path_buf, sizeof(path_buf), "%s/tmp", norm_root);
    if (n < 0 || (size_t)n >= sizeof(path_buf)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    memset(&chm_o, 0, sizeof(chm_o));
    chm_o.mode    = (mode_t)01777;
    chm_o.sysroot = norm_root;
    (void)runepkg_spinmatter_chmod(&chm_o, path_buf);

    /* Usr-merge symlinks */
    if (!opts || opts->usr_merge) {
        static const char *um_dirs[3] = { "bin", "sbin", "lib" };
        memset(&ln_o, 0, sizeof(ln_o));
        ln_o.symbolic = 1;
        ln_o.force    = 1;
        ln_o.sysroot  = norm_root;

        for (i = 0; i < 3; i++) {
            char target_rel[32];
            snprintf(target_rel, sizeof(target_rel), "usr/%s", um_dirs[i]);
            n = snprintf(path_buf, sizeof(path_buf), "%s/%s", norm_root, um_dirs[i]);
            if (n < 0 || (size_t)n >= sizeof(path_buf)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            st = runepkg_mirrormatter_link(&ln_o, target_rel, path_buf);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
        }

        if (strcmp(deb_arch, "amd64") == 0 || strcmp(deb_arch, "x86_64") == 0) {
            n = snprintf(path_buf, sizeof(path_buf), "%s/usr/lib64", norm_root);
            if (n < 0 || (size_t)n >= sizeof(path_buf)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            st = runepkg_neomatter_mkdir(&mk, path_buf);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            n = snprintf(path_buf, sizeof(path_buf), "%s/lib64", norm_root);
            if (n < 0 || (size_t)n >= sizeof(path_buf)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            st = runepkg_mirrormatter_link(&ln_o, "usr/lib64", path_buf);
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
        }
    }

    /* Target arch marker consumed by runepkg_psychic */
    n = snprintf(path_buf, sizeof(path_buf), "%s/etc/runepkg_target_arch", norm_root);
    if (n < 0 || (size_t)n >= sizeof(path_buf)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    fp = fopen(path_buf, "w");
    if (!fp) {
        return runepkg_matter_errno_to_status(errno);
    }
    fprintf(fp, "%s:%s\n", deb_arch, gnu_triplet);
    fclose(fp);

    /* Seed empty /var/lib/dpkg/status if requested and absent */
    if (!opts || opts->seed_dpkg) {
        struct stat st_info;
        n = snprintf(path_buf, sizeof(path_buf), "%s/var/lib/dpkg/status", norm_root);
        if (n < 0 || (size_t)n >= sizeof(path_buf)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        if (lstat(path_buf, &st_info) != 0) {
            fp = fopen(path_buf, "w");
            if (!fp) {
                return runepkg_matter_errno_to_status(errno);
            }
            fclose(fp);
        }
    }

    return RUNEPKG_MATTER_OK;
}
