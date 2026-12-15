/******************************************************************************
- Filename:    utility_spinmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Metadata restoration engine: POSIX chmod, lchown, and utimensat microsecond timestamps
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_SPINMATTER_H
#define UTILITY_SPINMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    mode_t      mode;
    const char *sysroot;
} utility_chmod_opts_t;

typedef struct {
    uid_t       uid;         /* (uid_t)-1 = leave unchanged */
    gid_t       gid;         /* (gid_t)-1 = leave unchanged */
    int         no_deref;    /* 1 = lchown (default for package extraction) */
    const char *sysroot;
} utility_chown_opts_t;

typedef struct {
    int         no_create;   /* 1 = touch -c */
    int         use_explicit;/* 1 = apply explicit_sec/nsec instead of UTIME_NOW */
    long        atime_sec;
    long        atime_nsec;
    long        mtime_sec;
    long        mtime_nsec;
    const char *ref_path;    /* Optional reference file (touch -r) */
    const char *sysroot;
} utility_touch_opts_t;

utility_matter_status_t utility_spinmatter_parse_octal_mode(
    const char *mode_str,
    mode_t     *out_mode
);

utility_matter_status_t utility_spinmatter_parse_uid_gid(
    const char *spec,
    uid_t      *out_uid,
    gid_t      *out_gid
);

utility_matter_status_t utility_spinmatter_parse_touch_stamp(
    const char *stamp,
    long       *out_sec
);

utility_matter_status_t utility_spinmatter_chmod(
    const utility_chmod_opts_t *opts,
    const char                 *path
);

utility_matter_status_t utility_spinmatter_chown(
    const utility_chown_opts_t *opts,
    const char                 *path
);

utility_matter_status_t utility_spinmatter_touch(
    const utility_touch_opts_t *opts,
    const char                 *path
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_SPINMATTER_H */
