/******************************************************************************
- Filename:    utility_fluxmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Unified decompression stream dispatcher bridging raw, gzip (zlib), xz (liblzma), and zstd (libzstd) streams
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_FLUXMATTER_H
#define UTILITY_FLUXMATTER_H

#if defined(RUNEPKG_HAVE_ZLIB) && !defined(UTILITY_HAVE_ZLIB)
#define UTILITY_HAVE_ZLIB 1
#endif
#if defined(RUNEPKG_HAVE_LZMA) && !defined(UTILITY_HAVE_LZMA)
#define UTILITY_HAVE_LZMA 1
#endif
#if defined(RUNEPKG_HAVE_ZSTD) && !defined(UTILITY_HAVE_ZSTD)
#define UTILITY_HAVE_ZSTD 1
#endif

#include "utility_archive_contracts.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns 1 if support for the requested compression format was compiled in,
 * 0 otherwise. UTILITY_FMT_RAW is always supported.
 */
int utility_fluxmatter_has_codec(utility_format_t fmt);

/*
 * Detects compression format from a filename suffix (e.g. ".gz", ".xz", ".zst").
 * Returns UTILITY_FMT_RAW if uncompressed (e.g. ".tar") or unknown.
 */
utility_format_t utility_fluxmatter_format_from_name(const char *filename);

/*
 * Decompresses an entire input stream to an output stream using the specified
 * codec and bomb cap (used by gzip -dc / xz -dc / zstd -dc applets).
 */
utility_matter_status_t utility_fluxmatter_decompress_stream(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream,
    utility_format_t  fmt,
    uint64_t          max_out_bytes
);

/*
 * Compresses an entire input stream to an output stream using the specified
 * codec (used by package build and tar compression routines).
 * If the codec is not compiled in or UTILITY_FMT_RAW is requested, passes
 * stream data directly uncompressed.
 */
utility_matter_status_t utility_fluxmatter_compress_stream(
    utility_stream_t *in_stream,
    utility_stream_t *out_stream,
    utility_format_t  fmt
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_FLUXMATTER_H */
