/******************************************************************************
- Filename:    utility_voidmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Non-symlink-following safe recursive directory/file removal engine with root-protection and journal callbacks
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_VOIDMATTER_H
#define UTILITY_VOIDMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int                       recursive;   /* 1 = rm -r */
    int                       force;       /* 1 = ignore ENOENT */
    const char               *sysroot;     /* Optional jail root; refuses to delete sysroot itself or "/" */
    utility_matter_journal_fn journal_fn;  /* Optional rollback/audit journal callback */
    void                     *journal_ctx;
} utility_rm_opts_t;

typedef utility_rm_opts_t runepkg_rm_opts_t;

utility_matter_status_t utility_voidmatter_remove(
    const utility_rm_opts_t *opts,
    const char              *path
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_VOIDMATTER_H */
