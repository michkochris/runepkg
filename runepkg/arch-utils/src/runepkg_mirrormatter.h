/******************************************************************************
- Filename:    runepkg_mirrormatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Direct symlink() and link() primitives with sysroot jail containment checks
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_MIRRORMATTER_H
#define RUNEPKG_MIRRORMATTER_H

#include "runepkg_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int                       symbolic;    /* 1 = ln -s, 0 = hardlink */
    int                       force;       /* 1 = unlink existing link_path first */
    const char               *sysroot;     /* Optional jail root */
    runepkg_matter_journal_fn journal_fn;
    void                     *journal_ctx;
} runepkg_ln_opts_t;

runepkg_matter_status_t runepkg_mirrormatter_link(
    const runepkg_ln_opts_t *opts,
    const char              *target_path,
    const char              *link_path
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_MIRRORMATTER_H */
