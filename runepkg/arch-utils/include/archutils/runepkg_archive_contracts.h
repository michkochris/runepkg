/******************************************************************************
- Filename:    runepkg_archive_contracts.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Stage-2 clean-room C89 interface contracts locking the narrow boundaries for darkmatter (ar), fluxmatter (gz/xz/zst), submatter/oddmatter (tar), and exomatter (.deb)
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_ARCHIVE_CONTRACTS_H
#define RUNEPKG_ARCHIVE_CONTRACTS_H

#include "runepkg_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. runepkg_darkmatter (ar archive stream parser)
 * ========================================================================== */
typedef struct {
    char     name[64];
    uint64_t size;
    mode_t   mode;
    long     mtime;
    uid_t    uid;
    gid_t    gid;
} runepkg_ar_member_t;

typedef runepkg_matter_status_t (*runepkg_ar_member_cb)(
    const runepkg_ar_member_t *member,
    runepkg_stream_t          *member_stream,
    void                      *user_ctx
);

/* Iterates all ar members directly from an abstract stream (zero /usr/bin/ar). */
runepkg_matter_status_t runepkg_darkmatter_iterate(
    runepkg_stream_t    *ar_stream,
    runepkg_ar_member_cb cb,
    void                *user_ctx
);

/* ============================================================================
 * 2. runepkg_fluxmatter (pluggable decompression stream dispatcher)
 * ========================================================================== */
typedef struct {
    runepkg_format_t fmt;
    uint64_t         max_out_bytes; /* Decompression bomb cap */
} runepkg_flux_opts_t;

/* Wraps compressed_in into a decompressed runepkg_stream_t (raw/gz/xz/zst). */
runepkg_matter_status_t runepkg_fluxmatter_open_decompress(
    runepkg_stream_t          *compressed_in,
    const runepkg_flux_opts_t *opts,
    runepkg_stream_t          *out_stream
);

/* ============================================================================
 * 3. runepkg_submatter & runepkg_oddmatter (USTAR + GNU/PAX tar streaming)
 * ========================================================================== */
typedef runepkg_matter_status_t (*runepkg_tar_entry_cb)(
    const runepkg_entry_t *entry,
    runepkg_stream_t      *payload_stream, /* NULL for non-regular entries */
    void                  *user_ctx
);

typedef struct {
    const char *sysroot;         /* Optional jail root for path validation */
    uint64_t    max_entry_bytes; /* Per-entry size cap */
    uint64_t    max_total_bytes; /* Cumulative archive extraction cap */
    int         strip_leading_dot;
} runepkg_tar_opts_t;

/* Single-pass streaming tar reader emitting normalized runepkg_entry_t descriptors. */
runepkg_matter_status_t runepkg_submatter_iterate(
    runepkg_stream_t         *tar_stream,
    const runepkg_tar_opts_t *opts,
    runepkg_tar_entry_cb      cb,
    void                     *user_ctx
);

/* ============================================================================
 * 4. runepkg_exomatter (.deb container orchestrator)
 * ========================================================================== */
typedef struct {
    const char *sysroot;
    const char *control_out_dir;
    const char *data_out_dir;
    uint64_t    max_total_bytes;
    int         preserve_owners;
} runepkg_deb_extract_opts_t;

runepkg_matter_status_t runepkg_exomatter_extract_deb(
    const char                       *deb_path,
    const runepkg_deb_extract_opts_t *opts
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_ARCHIVE_CONTRACTS_H */
