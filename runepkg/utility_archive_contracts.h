/******************************************************************************
- Filename:    utility_archive_contracts.h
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

#ifndef UTILITY_ARCHIVE_CONTRACTS_H
#define UTILITY_ARCHIVE_CONTRACTS_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. utility_darkmatter (ar archive stream parser)
 * ========================================================================== */
typedef struct {
    char     name[64];
    uint64_t size;
    mode_t   mode;
    long     mtime;
    uid_t    uid;
    gid_t    gid;
} utility_ar_member_t;

typedef utility_matter_status_t (*utility_ar_member_cb)(
    const utility_ar_member_t *member,
    utility_stream_t          *member_stream,
    void                      *user_ctx
);

/* Iterates all ar members directly from an abstract stream (zero /usr/bin/ar). */
utility_matter_status_t utility_darkmatter_iterate(
    utility_stream_t    *ar_stream,
    utility_ar_member_cb cb,
    void                *user_ctx
);

/* ============================================================================
 * 2. utility_fluxmatter (pluggable decompression stream dispatcher)
 * ========================================================================== */
typedef struct {
    utility_format_t fmt;
    uint64_t         max_out_bytes; /* Decompression bomb cap */
} utility_flux_opts_t;

/* Wraps compressed_in into a decompressed utility_stream_t (raw/gz/xz/zst). */
utility_matter_status_t utility_fluxmatter_open_decompress(
    utility_stream_t          *compressed_in,
    const utility_flux_opts_t *opts,
    utility_stream_t          *out_stream
);

/* ============================================================================
 * 3. utility_submatter & utility_oddmatter (USTAR + GNU/PAX tar streaming)
 * ========================================================================== */
typedef utility_matter_status_t (*utility_tar_entry_cb)(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream, /* NULL for non-regular entries */
    void                  *user_ctx
);

typedef struct {
    const char *sysroot;         /* Optional jail root for path validation */
    uint64_t    max_entry_bytes; /* Per-entry size cap */
    uint64_t    max_total_bytes; /* Cumulative archive extraction cap */
    int         strip_leading_dot;
} utility_tar_opts_t;

typedef utility_tar_opts_t runepkg_tar_opts_t;

/* Single-pass streaming tar reader emitting normalized utility_entry_t descriptors. */
utility_matter_status_t utility_submatter_iterate(
    utility_stream_t         *tar_stream,
    const utility_tar_opts_t *opts,
    utility_tar_entry_cb      cb,
    void                     *user_ctx
);

/* ============================================================================
 * 4. utility_exomatter (.deb container orchestrator)
 * ========================================================================== */
typedef struct {
    const char *sysroot;
    const char *control_out_dir;
    const char *data_out_dir;
    uint64_t    max_total_bytes;
    int         preserve_owners;
} utility_deb_extract_opts_t;

utility_matter_status_t utility_exomatter_extract_deb(
    const char                       *deb_path,
    const utility_deb_extract_opts_t *opts
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_ARCHIVE_CONTRACTS_H */
