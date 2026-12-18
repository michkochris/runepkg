/******************************************************************************
- Filename:    utility_zstd.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Clean-room GPLv3 C89 streaming ZSTD wrapper (using libzstd)
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_zstd.h"
#include "utility_utilities.h"
#include <zstd.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>

utility_error_t utility_zstd_decompress_fd(int fd_in, int fd_out) {
    size_t buffInSize = ZSTD_DStreamInSize();
    void*  buffIn     = utility_secure_malloc(buffInSize);
    size_t buffOutSize = ZSTD_DStreamOutSize();
    void*  buffOut    = utility_secure_malloc(buffOutSize);
    ZSTD_DStream* const dctx = ZSTD_createDStream();
    utility_error_t res = UTILITY_SUCCESS;
    size_t initResult;

    if (!buffIn || !buffOut || !dctx) {
        res = UTILITY_ERROR_MEMORY_ALLOCATION;
        goto cleanup;
    }

    initResult = ZSTD_initDStream(dctx);
    if (ZSTD_isError(initResult)) {
        res = UTILITY_ERROR;
        goto cleanup;
    }

    while (1) {
        ssize_t readSize = read(fd_in, buffIn, buffInSize);
        ZSTD_inBuffer input;
        if (readSize < 0) {
            res = UTILITY_ERROR;
            break;
        }
        if (readSize == 0) break;

        input.src = buffIn;
        input.size = (size_t)readSize;
        input.pos = 0;

        while (input.pos < input.size) {
            ZSTD_outBuffer output;
            size_t ret;

            output.dst = buffOut;
            output.size = buffOutSize;
            output.pos = 0;

            ret = ZSTD_decompressStream(dctx, &output, &input);
            if (ZSTD_isError(ret)) {
                res = UTILITY_ERROR;
                goto cleanup;
            }
            if (output.pos > 0) {
                ssize_t written = write(fd_out, buffOut, output.pos);
                if (written < 0 || (size_t)written != output.pos) {
                    res = UTILITY_ERROR;
                    goto cleanup;
                }
            }
        }
    }

cleanup:
    if (dctx) ZSTD_freeDStream(dctx);
    utility_secure_free((void*)&buffIn, buffInSize);
    utility_secure_free((void*)&buffOut, buffOutSize);
    return res;
}

utility_error_t utility_zstd_compress_fd(int fd_in, int fd_out, int compression_level) {
    size_t buffInSize = ZSTD_CStreamInSize();
    void*  buffIn     = utility_secure_malloc(buffInSize);
    size_t buffOutSize = ZSTD_CStreamOutSize();
    void*  buffOut    = utility_secure_malloc(buffOutSize);
    ZSTD_CStream* const cctx = ZSTD_createCStream();
    utility_error_t res = UTILITY_SUCCESS;
    size_t initResult;

    if (!buffIn || !buffOut || !cctx) {
        res = UTILITY_ERROR_MEMORY_ALLOCATION;
        goto cleanup;
    }

    initResult = ZSTD_initCStream(cctx, compression_level);
    if (ZSTD_isError(initResult)) {
        res = UTILITY_ERROR;
        goto cleanup;
    }

    while (1) {
        ssize_t readSize = read(fd_in, buffIn, buffInSize);
        int lastChunk;
        ZSTD_inBuffer input;
        int finished;

        if (readSize < 0) {
            res = UTILITY_ERROR;
            break;
        }

        lastChunk = (readSize == 0);
        input.src = buffIn;
        input.size = (size_t)readSize;
        input.pos = 0;

        do {
            ZSTD_outBuffer output;
            size_t remaining;

            output.dst = buffOut;
            output.size = buffOutSize;
            output.pos = 0;

            remaining = ZSTD_compressStream2(cctx, &output, &input, lastChunk ? ZSTD_e_end : ZSTD_e_continue);
            if (ZSTD_isError(remaining)) {
                res = UTILITY_ERROR;
                goto cleanup;
            }
            if (output.pos > 0) {
                ssize_t written = write(fd_out, buffOut, output.pos);
                if (written < 0 || (size_t)written != output.pos) {
                    res = UTILITY_ERROR;
                    goto cleanup;
                }
            }
            finished = lastChunk ? (remaining == 0) : (input.pos == input.size);
        } while (!finished);

        if (lastChunk) break;
    }

cleanup:
    if (cctx) ZSTD_freeCStream(cctx);
    utility_secure_free((void*)&buffIn, buffInSize);
    utility_secure_free((void*)&buffOut, buffOutSize);
    return res;
}
