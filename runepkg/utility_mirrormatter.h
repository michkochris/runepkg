/******************************************************************************
- Filename:    utility_mirrormatter.h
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

#ifndef UTILITY_MIRRORMATTER_H
#define UTILITY_MIRRORMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int                       symbolic;    /* 1 = ln -s, 0 = hardlink */
    int                       force;       /* 1 = unlink existing link_path first */
    const char               *sysroot;     /* Optional jail root */
    utility_matter_journal_fn journal_fn;
    void                     *journal_ctx;
} utility_ln_opts_t;

utility_matter_status_t utility_mirrormatter_link(
    const utility_ln_opts_t *opts,
    const char              *target_path,
    const char              *link_path
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_MIRRORMATTER_H */
