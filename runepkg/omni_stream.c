/*
 * omni_stream.c - Tier 1 Pure C89 Universal Streaming Sink Pipeline
 * GPLv3 - Zero-Dependency Static musl Floor
 */

#include "omni_bridge.h"
#include <unistd.h>

typedef struct {
    int fd;
    size_t total_written;
} omni_fd_sink_ctx_t;

size_t omni_fd_data_sink(const uint8_t *data, size_t len, void *user_data) {
    omni_fd_sink_ctx_t *ctx = (omni_fd_sink_ctx_t *)user_data;
    size_t written = 0;
    ssize_t n = 0;

    if (!ctx || ctx->fd < 0) return 0;

    while (written < len) {
        n = write(ctx->fd, data + written, len - written);
        if (n <= 0) {
            break;
        }
        written += (size_t)n;
    }
    ctx->total_written += written;
    return written;
}

size_t omni_null_data_sink(const uint8_t *data, size_t len, void *user_data) {
    (void)user_data;
    (void)data;
    return len;
}
