/******************************************************************************
- Filename:    runepkg_redmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 emergency repair engine for symlinks and dpkg status integrity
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
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_neomatter.h"
#include "runepkg_redmatter.h"
#include "runepkg_truematter.h"

static runepkg_matter_status_t red_scan_dir(
    const char                 *sysroot,
    const char                 *cur_dir,
    int                         depth,
    runepkg_redmatter_report_t *rep,
    runepkg_matter_journal_fn   journal_fn,
    void                       *journal_ctx
) {
    DIR *dp;
    struct dirent *ent;

    if (depth > 64) {
        return RUNEPKG_MATTER_OK;
    }

    dp = opendir(cur_dir);
    if (!dp) {
        return RUNEPKG_MATTER_OK;
    }

    while ((ent = readdir(dp)) != NULL) {
        char child[PATH_MAX];
        struct stat st_info;
        int n;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        n = snprintf(child, sizeof(child), "%s/%s", cur_dir, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            continue;
        }
        if (lstat(child, &st_info) != 0) {
            continue;
        }

        if (S_ISLNK(st_info.st_mode)) {
            char resolved[PATH_MAX];
            struct stat target_st;
            runepkg_matter_status_t st;

            rep->total_symlinks++;
            st = runepkg_truematter_readlink_f(sysroot, child, resolved, sizeof(resolved));
            if (st == RUNEPKG_MATTER_ERR_SYMLOOP) {
                rep->looping_symlinks++;
                if (journal_fn) {
                    journal_fn(journal_ctx, "symloop", child);
                }
            } else if (st == RUNEPKG_MATTER_ERR_BOUNDARY) {
                rep->jail_escapes++;
                if (journal_fn) {
                    journal_fn(journal_ctx, "jail-escape", child);
                }
            } else if (st != RUNEPKG_MATTER_OK || lstat(resolved, &target_st) != 0) {
                rep->broken_symlinks++;
                if (journal_fn) {
                    journal_fn(journal_ctx, "broken-link", child);
                }
            }
        } else if (S_ISDIR(st_info.st_mode)) {
            (void)red_scan_dir(sysroot, child, depth + 1, rep, journal_fn, journal_ctx);
        }
    }

    closedir(dp);
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_redmatter_scan_symlinks(
    const char                 *sysroot,
    runepkg_redmatter_report_t *out_report,
    runepkg_matter_journal_fn   journal_fn,
    void                       *journal_ctx
) {
    char norm_root[PATH_MAX];
    runepkg_matter_status_t st;

    if (!sysroot || sysroot[0] == '\0' || !out_report) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    memset(out_report, 0, sizeof(*out_report));
    st = runepkg_truematter_normalize_lexical(sysroot, 1, norm_root, sizeof(norm_root));
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    return red_scan_dir(norm_root, norm_root, 0, out_report, journal_fn, journal_ctx);
}

runepkg_matter_status_t runepkg_redmatter_audit_dpkg_status(
    const char                 *sysroot,
    int                         repair,
    runepkg_redmatter_report_t *out_report
) {
    char norm_root[PATH_MAX];
    char status_path[PATH_MAX];
    char info_dir[PATH_MAX];
    char bak_path[PATH_MAX];
    char tmp_path[PATH_MAX];
    FILE *in_fp;
    FILE *out_fp = NULL;
    char line[4096];
    char stanza_buf[16384];
    size_t stanza_len = 0;
    int has_pkg = 0;
    int has_status = 0;
    int corrupt_found = 0;
    int n;
    runepkg_mkdir_opts_t mk;
    runepkg_matter_status_t st;

    if (!sysroot || sysroot[0] == '\0' || !out_report) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    st = runepkg_truematter_normalize_lexical(sysroot, 1, norm_root, sizeof(norm_root));
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    n = snprintf(status_path, sizeof(status_path), "%s/var/lib/dpkg/status", norm_root);
    if (n < 0 || (size_t)n >= sizeof(status_path)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    n = snprintf(info_dir, sizeof(info_dir), "%s/var/lib/dpkg/info", norm_root);
    if (n < 0 || (size_t)n >= sizeof(info_dir)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }

    in_fp = fopen(status_path, "r");
    if (!in_fp) {
        out_report->dpkg_status_present = 0;
        if (!repair) {
            return RUNEPKG_MATTER_ERR_NOTFOUND;
        }
        memset(&mk, 0, sizeof(mk));
        mk.parents = 1;
        mk.mode    = (mode_t)0755;
        mk.sysroot = norm_root;
        st = runepkg_neomatter_mkdir(&mk, info_dir);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        out_fp = fopen(status_path, "w");
        if (!out_fp) {
            return runepkg_matter_errno_to_status(errno);
        }
        fclose(out_fp);
        out_report->dpkg_status_present  = 1;
        out_report->dpkg_status_repaired = 1;
        return RUNEPKG_MATTER_OK;
    }

    out_report->dpkg_status_present = 1;

    if (repair) {
        runepkg_cp_opts_t cp_o;
        n = snprintf(bak_path, sizeof(bak_path), "%s.redmatter.bak", status_path);
        if (n < 0 || (size_t)n >= sizeof(bak_path)) {
            fclose(in_fp);
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        n = snprintf(tmp_path, sizeof(tmp_path), "%s.redmatter.tmp.%ld", status_path, (long)getpid());
        if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
            fclose(in_fp);
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memset(&cp_o, 0, sizeof(cp_o));
        cp_o.force  = 1;
        cp_o.atomic = 1;
        cp_o.sysroot = norm_root;
        (void)runepkg_neomatter_copy_file(&cp_o, status_path, bak_path);

        out_fp = fopen(tmp_path, "w");
        if (!out_fp) {
            fclose(in_fp);
            return runepkg_matter_errno_to_status(errno);
        }
    }

    while (fgets(line, (int)sizeof(line), in_fp) != NULL) {
        if (line[0] == '\n' || (line[0] == '\r' && line[1] == '\n')) {
            if (stanza_len > 0) {
                if (has_pkg && has_status) {
                    if (out_fp) {
                        fwrite(stanza_buf, 1, stanza_len, out_fp);
                        fputc('\n', out_fp);
                    }
                } else {
                    corrupt_found = 1;
                }
                stanza_len = 0;
                has_pkg    = 0;
                has_status = 0;
            }
            continue;
        }

        if (strncmp(line, "Package:", 8) == 0) {
            has_pkg = 1;
        } else if (strncmp(line, "Status:", 7) == 0) {
            has_status = 1;
        }

        {
            size_t llen = strlen(line);
            if (stanza_len + llen < sizeof(stanza_buf)) {
                memcpy(stanza_buf + stanza_len, line, llen);
                stanza_len += llen;
            } else {
                corrupt_found = 1;
            }
        }
    }

    if (stanza_len > 0) {
        if (has_pkg && has_status) {
            if (out_fp) {
                fwrite(stanza_buf, 1, stanza_len, out_fp);
                fputc('\n', out_fp);
            }
        } else {
            corrupt_found = 1;
        }
    }

    fclose(in_fp);

    if (out_fp) {
        fclose(out_fp);
        if (corrupt_found) {
            if (rename(tmp_path, status_path) != 0) {
                unlink(tmp_path);
                return runepkg_matter_errno_to_status(errno);
            }
            out_report->dpkg_status_repaired = 1;
        } else {
            unlink(tmp_path);
        }
    }

    return (corrupt_found && !repair) ? RUNEPKG_MATTER_ERR_CORRUPT : RUNEPKG_MATTER_OK;
}
