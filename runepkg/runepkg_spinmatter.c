/******************************************************************************
- Filename:    runepkg_spinmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 metadata restoration: chmod, lchown, and utimensat timestamps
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
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "runepkg_spinmatter.h"
#include "runepkg_truematter.h"

runepkg_matter_status_t runepkg_spinmatter_parse_octal_mode(
    const char *mode_str,
    mode_t     *out_mode
) {
    unsigned long val = 0;
    const char *p;

    if (!mode_str || mode_str[0] == '\0' || !out_mode) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    for (p = mode_str; *p != '\0'; p++) {
        if (*p < '0' || *p > '7') {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        val = (val << 3) | (unsigned long)(*p - '0');
        if (val > 07777UL) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
    }

    *out_mode = (mode_t)val;
    return RUNEPKG_MATTER_OK;
}

static int parse_u32_decimal(const char *s, size_t len, unsigned long *out_val) {
    size_t i;
    unsigned long v = 0;

    if (!s || len == 0 || !out_val) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return -1;
        }
        if (v > 429496729UL) {
            return -1;
        }
        v = v * 10UL + (unsigned long)(s[i] - '0');
    }
    *out_val = v;
    return 0;
}

runepkg_matter_status_t runepkg_spinmatter_parse_uid_gid(
    const char *spec,
    uid_t      *out_uid,
    gid_t      *out_gid
) {
    const char *colon;
    unsigned long val;

    if (!spec || spec[0] == '\0' || !out_uid || !out_gid) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    *out_uid = (uid_t)-1;
    *out_gid = (gid_t)-1;

    colon = strchr(spec, ':');
    if (!colon) {
        if (parse_u32_decimal(spec, strlen(spec), &val) != 0) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        *out_uid = (uid_t)val;
        return RUNEPKG_MATTER_OK;
    }

    if (colon > spec) {
        if (parse_u32_decimal(spec, (size_t)(colon - spec), &val) != 0) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        *out_uid = (uid_t)val;
    }

    if (colon[1] != '\0') {
        if (parse_u32_decimal(colon + 1, strlen(colon + 1), &val) != 0) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        *out_gid = (gid_t)val;
    }

    if (*out_uid == (uid_t)-1 && *out_gid == (gid_t)-1) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }
    return RUNEPKG_MATTER_OK;
}

/*
 * Civil date to days since 1970-01-01 (pure integer calendar math).
 * Avoids non-POSIX timegm() and TZ mutations in strict C89.
 */
static long spin_days_from_civil(int year, int month, int day) {
    long y = (long)year - (month <= 2 ? 1L : 0L);
    long era = (y >= 0 ? y : y - 399L) / 400L;
    long yoe = y - era * 400L;
    long doy = (153L * (month + (month > 2 ? -3 : 9)) + 2L) / 5L + day - 1L;
    long doe = yoe * 365L + yoe / 4L - yoe / 100L + doy;
    return era * 146097L + doe - 719468L;
}

static int parse_2digits(const char *s, int *out_v) {
    if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1])) {
        return -1;
    }
    *out_v = (s[0] - '0') * 10 + (s[1] - '0');
    return 0;
}

runepkg_matter_status_t runepkg_spinmatter_parse_touch_stamp(
    const char *stamp,
    long       *out_sec
) {
    const char *dot;
    size_t main_len;
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int min_v = 0;
    int sec_v = 0;
    size_t off = 0;
    long days;

    if (!stamp || !out_sec) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    dot = strchr(stamp, '.');
    if (dot) {
        main_len = (size_t)(dot - stamp);
        if (strlen(dot + 1) != 2 || parse_2digits(dot + 1, &sec_v) != 0 || sec_v > 60) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
    } else {
        main_len = strlen(stamp);
    }

    if (main_len == 12) {
        int cc = 0;
        int yy = 0;
        if (parse_2digits(stamp, &cc) != 0 || parse_2digits(stamp + 2, &yy) != 0) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        year = cc * 100 + yy;
        off = 4;
    } else if (main_len == 10) {
        int yy = 0;
        if (parse_2digits(stamp, &yy) != 0) {
            return RUNEPKG_MATTER_ERR_INVAL;
        }
        year = (yy >= 69) ? (1900 + yy) : (2000 + yy);
        off = 2;
    } else {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (parse_2digits(stamp + off,     &month) != 0 ||
        parse_2digits(stamp + off + 2, &day)   != 0 ||
        parse_2digits(stamp + off + 4, &hour)  != 0 ||
        parse_2digits(stamp + off + 6, &min_v) != 0) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || min_v > 59) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    days = spin_days_from_civil(year, month, day);
    *out_sec = days * 86400L + (long)hour * 3600L + (long)min_v * 60L + (long)sec_v;
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_spinmatter_chmod(
    const runepkg_chmod_opts_t *opts,
    const char                 *path
) {
    char norm_path[PATH_MAX];
    runepkg_matter_status_t mstat;

    if (!opts || !path || path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (opts->sysroot && opts->sysroot[0] != '\0') {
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

    if (chmod(norm_path, opts->mode) != 0) {
        return runepkg_matter_errno_to_status(errno);
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_spinmatter_chown(
    const runepkg_chown_opts_t *opts,
    const char                 *path
) {
    char norm_path[PATH_MAX];
    runepkg_matter_status_t mstat;
    int rc;

    if (!opts || !path || path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (opts->sysroot && opts->sysroot[0] != '\0') {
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

    if (opts->no_deref) {
        rc = lchown(norm_path, opts->uid, opts->gid);
    } else {
        rc = chown(norm_path, opts->uid, opts->gid);
    }

    if (rc != 0) {
        return runepkg_matter_errno_to_status(errno);
    }
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_spinmatter_touch(
    const runepkg_touch_opts_t *opts,
    const char                 *path
) {
    char norm_path[PATH_MAX];
    struct stat st_info;
    struct timespec times[2];
    runepkg_matter_status_t mstat;

    if (!path || path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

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

    if (lstat(norm_path, &st_info) != 0) {
        if (errno == ENOENT) {
            int fd;
            if (opts && opts->no_create) {
                return RUNEPKG_MATTER_OK;
            }
            fd = open(norm_path, O_WRONLY | O_CREAT, (mode_t)0644);
            if (fd < 0) {
                return runepkg_matter_errno_to_status(errno);
            }
            close(fd);
        } else {
            return runepkg_matter_errno_to_status(errno);
        }
    }

    if (opts && opts->ref_path && opts->ref_path[0] != '\0') {
        struct stat ref_st;
        if (stat(opts->ref_path, &ref_st) != 0) {
            return runepkg_matter_errno_to_status(errno);
        }
        times[0].tv_sec  = ref_st.st_atim.tv_sec;
        times[0].tv_nsec = ref_st.st_atim.tv_nsec;
        times[1].tv_sec  = ref_st.st_mtim.tv_sec;
        times[1].tv_nsec = ref_st.st_mtim.tv_nsec;
    } else if (opts && opts->use_explicit) {
        times[0].tv_sec  = (time_t)opts->atime_sec;
        times[0].tv_nsec = opts->atime_nsec;
        times[1].tv_sec  = (time_t)opts->mtime_sec;
        times[1].tv_nsec = opts->mtime_nsec;
    } else {
        times[0].tv_sec  = 0;
        times[0].tv_nsec = UTIME_NOW;
        times[1].tv_sec  = 0;
        times[1].tv_nsec = UTIME_NOW;
    }

    if (utimensat(AT_FDCWD, norm_path, times, AT_SYMLINK_NOFOLLOW) != 0) {
        return runepkg_matter_errno_to_status(errno);
    }
    return RUNEPKG_MATTER_OK;
}
