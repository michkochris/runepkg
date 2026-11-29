/******************************************************************************
- Filename:    runepkg_submatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 single-pass streaming USTAR/GNU/PAX tar parser and safe extractor
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_SUBMATTER_H
#define RUNEPKG_SUBMATTER_H

#include "runepkg_archive_contracts.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Streaming extractor: reads a tar stream in a single pass and extracts
 * files, directories, symlinks, and hardlinks into dst_dir using Layer-1
 * clean-room primitives (neomatter, mirrormatter, spinmatter, truematter).
 */
runepkg_matter_status_t runepkg_submatter_extract_to_dir(
    runepkg_stream_t         *tar_stream,
    const char               *dst_dir,
    const runepkg_tar_opts_t *opts,
    int                       preserve_owners
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_SUBMATTER_H */
