/******************************************************************************
- Filename:    runepkg_spinmatter.h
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

#ifndef RUNEPKG_SPINMATTER_H
#define RUNEPKG_SPINMATTER_H

#include "runepkg_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    mode_t      mode;
    const char *sysroot;
} runepkg_chmod_opts_t;

typedef struct {
    uid_t       uid;         /* (uid_t)-1 = leave unchanged */
    gid_t       gid;         /* (gid_t)-1 = leave unchanged */
    int         no_deref;    /* 1 = lchown (default for package extraction) */
    const char *sysroot;
} runepkg_chown_opts_t;

typedef struct {
    int         no_create;   /* 1 = touch -c */
    int         use_explicit;/* 1 = apply explicit_sec/nsec instead of UTIME_NOW */
    long        atime_sec;
    long        atime_nsec;
    long        mtime_sec;
    long        mtime_nsec;
    const char *ref_path;    /* Optional reference file (touch -r) */
    const char *sysroot;
} runepkg_touch_opts_t;

runepkg_matter_status_t runepkg_spinmatter_parse_octal_mode(
    const char *mode_str,
    mode_t     *out_mode
);

runepkg_matter_status_t runepkg_spinmatter_parse_uid_gid(
    const char *spec,
    uid_t      *out_uid,
    gid_t      *out_gid
);

runepkg_matter_status_t runepkg_spinmatter_parse_touch_stamp(
    const char *stamp,
    long       *out_sec
);

runepkg_matter_status_t runepkg_spinmatter_chmod(
    const runepkg_chmod_opts_t *opts,
    const char                 *path
);

runepkg_matter_status_t runepkg_spinmatter_chown(
    const runepkg_chown_opts_t *opts,
    const char                 *path
);

runepkg_matter_status_t runepkg_spinmatter_touch(
    const runepkg_touch_opts_t *opts,
    const char                 *path
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_SPINMATTER_H */
