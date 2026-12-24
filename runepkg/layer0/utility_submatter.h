/******************************************************************************
- Filename:    utility_submatter.h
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

#ifndef UTILITY_SUBMATTER_H
#define UTILITY_SUBMATTER_H

#include "utility_archive_contracts.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Streaming extractor: reads a tar stream in a single pass and extracts
 * files, directories, symlinks, and hardlinks into dst_dir using Layer-1
 * clean-room primitives (neomatter, mirrormatter, spinmatter, truematter).
 */
utility_matter_status_t utility_submatter_extract_to_dir(
    utility_stream_t         *tar_stream,
    const char               *dst_dir,
    const utility_tar_opts_t *opts,
    int                       preserve_owners
);

/*
 * Streaming tar writer: walks src_dir recursively and writes a deterministic
 * USTAR archive to out_stream. Normalizes UIDs/GIDs to 0:0 by default.
 */
utility_matter_status_t utility_submatter_create_tar(
    const char               *src_dir,
    utility_stream_t         *out_stream,
    const utility_tar_opts_t *opts
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_SUBMATTER_H */
