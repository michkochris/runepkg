/******************************************************************************
- Filename:    utility_zstd.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room GPLv3 C89 streaming ZSTD wrapper (using libzstd)
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_ZSTD_H
#define UTILITY_ZSTD_H

#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Decompress a zstd stream from fd_in to fd_out */
utility_error_t utility_zstd_decompress_fd(int fd_in, int fd_out);

/* Compress a stream from fd_in to fd_out with zstd */
utility_error_t utility_zstd_compress_fd(int fd_in, int fd_out, int compression_level);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_ZSTD_H */
