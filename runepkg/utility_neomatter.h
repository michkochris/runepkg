/******************************************************************************
- Filename:    utility_neomatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room C89 recursive mkdir (-p), chunked file copy, recursive tree copy (-a), and atomic rename staging
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_NEOMATTER_H
#define UTILITY_NEOMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    mode_t                    mode;        /* Default 0755 if 0 */
    int                       parents;     /* 1 = mkdir -p */
    const char               *sysroot;     /* Optional jail root (NULL = host) */
    utility_matter_journal_fn journal_fn;  /* Optional action callback */
    void                     *journal_ctx;
} utility_mkdir_opts_t;

typedef struct {
    int                       recursive;   /* 1 = copy directories recursively */
    int                       preserve;    /* 1 = preserve mode, timestamps, symlinks (-a) */
    int                       force;       /* 1 = overwrite existing targets (-f) */
    int                       atomic;      /* 1 = stage to sibling temp file + rename() */
    uint64_t                  max_bytes;   /* 0 = unlimited */
    const char               *sysroot;     /* Optional destination jail root */
    utility_matter_journal_fn journal_fn;
    void                     *journal_ctx;
} utility_cp_opts_t;

typedef utility_cp_opts_t runepkg_cp_opts_t;

utility_matter_status_t utility_neomatter_mkdir(
    const utility_mkdir_opts_t *opts,
    const char                 *path
);

utility_matter_status_t utility_neomatter_copy_file(
    const utility_cp_opts_t *opts,
    const char              *src_path,
    const char              *dst_path
);

utility_matter_status_t utility_neomatter_copy_tree(
    const utility_cp_opts_t *opts,
    const char              *src_path,
    const char              *dst_path
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_NEOMATTER_H */
