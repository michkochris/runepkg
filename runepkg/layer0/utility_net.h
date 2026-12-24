/******************************************************************************
- Filename:    utility_net.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure ANSI C89 multithreaded POSIX socket floor with
               HTTP/1.1 -> HTTP/2 -> HTTP/3 scaling ABI invariants and Tier 3
               driver registration seam (zero UI, zero printf, zero ANSI).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_NET_H
#define ARCH_UTILS_UTILITY_NET_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_config.h"
#include "utility_stream.h"
#include "utility_http_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_NET_DEFAULT_MAX_REDIRECTS 5
#define UTILITY_NET_IO_BUF_SZ         16384

/* Scaling Invariant #3: Protocol selector (H1 today, H2/H3 via Tier 3 driver) */
typedef enum {
    UTILITY_PROTO_AUTO    = 0,
    UTILITY_PROTO_HTTP1_1 = 1,
    UTILITY_PROTO_HTTP2   = 2,
    UTILITY_PROTO_HTTP3   = 3
} utility_proto_t;

/* Zero-UI progress callback for Layer 1-3 callers */
typedef void (*utility_progress_fn)(uint64_t done, uint64_t total, void *ctx);

/* Scaling Invariant #1: Opaque session handle (outlives individual requests) */
typedef struct utility_net_session utility_net_session_t;

/* Transport request descriptor (Scaling Invariant #2: structured headers) */
typedef struct {
    const char                  *method;        /* NULL defaults to "GET" */
    const char                  *url;
    const utility_http_header_t *headers;
    size_t                       header_count;
    uint64_t                     range_start;   /* > 0 emits Range: bytes=N- */
    int                          max_redirects; /* <= 0 defaults to 5 */
    int                          connect_timeout_ms; /* <= 0 uses session cfg */
    int                          io_timeout_ms;      /* <= 0 uses session cfg */
    utility_sink_fn              body_sink;
    void                        *body_sink_ctx;
    utility_http_header_cb_fn    header_cb;
    void                        *header_cb_ctx;
    utility_progress_fn          progress_cb;
    void                        *progress_ctx;
} utility_net_req_t;

typedef struct {
    int             status_code;
    utility_proto_t negotiated_proto;
    uint64_t        content_length;
    uint64_t        bytes_received;
    int             redirects_followed;
    utility_error_t error;
} utility_net_resp_t;

/* Scaling Invariant #4: Tier 3 driver override vtable (e.g. omni_horizon_drv) */
typedef struct {
    const char *name;
    int         supports_tls;
    int         supports_http2;
    int         supports_http3;
    utility_error_t (*execute)(
        utility_net_session_t *session,
        const utility_net_req_t *req,
        utility_net_resp_t *resp
    );
    utility_error_t (*execute_batch)(
        utility_net_session_t *session,
        const utility_net_req_t *reqs,
        utility_net_resp_t *resps,
        size_t count
    );
} utility_net_driver_t;

/* Distro-blind parallel download job descriptor */
typedef struct {
    const char      *url;
    const char      *dest_path;
    const char      *expected_sha256; /* Optional 64-hex expected SHA-256 */
    uint64_t         expected_size;   /* Optional hint (0 if unknown) */
    int              allow_resume;    /* 1 to resume existing .part via Range: */
    /* Output fields populated by utility_repo_download_multiple() */
    int              http_status;
    uint64_t         bytes_written;
    char             actual_sha256[65];
    utility_error_t  result;
} utility_dl_job_t;

/* Pluggable TLS 1.3 / QUIC provider vtable (zero crypto deps in Layer 0) */
typedef struct {
    const char *name;
    int         supports_http2; /* ALPN h2 */
    int         supports_http3; /* QUIC h3 */
    utility_error_t (*connect)(
        int sock_fd,
        const char *sni_host,
        utility_proto_t desired_proto,
        int timeout_ms,
        void **out_tls_ctx,
        utility_proto_t *out_alpn_proto
    );
    long (*read)(void *tls_ctx, void *buf, size_t len, int *out_would_block);
    long (*write)(void *tls_ctx, const void *buf, size_t len, int *out_would_block);
    void (*close)(void *tls_ctx);
} utility_tls_driver_t;

/* Non-blocking transport handle shared by HTTP/1.1 and HTTP/2 engines */
typedef struct {
    int                         fd;
    const utility_tls_driver_t *tls;
    void                       *tls_ctx;
} utility_net_io_t;

/* Per-session connection pool observability (zero printf in Layer 0) */
typedef struct {
    uint32_t pool_hits;
    uint32_t pool_misses;
    uint32_t stale_retries;
    uint32_t idle_sockets;
    uint32_t altsvc_entries;
} utility_net_pool_stats_t;

/* Session lifecycle */
utility_net_session_t *utility_net_session_create(
    const utility_tri_cfg_t *cfg,
    utility_proto_t preferred_proto
);
void utility_net_session_destroy(utility_net_session_t *session);
const utility_tri_cfg_t *utility_net_session_config(const utility_net_session_t *session);
utility_proto_t utility_net_session_proto(const utility_net_session_t *session);
void utility_net_session_set_tls_driver(
    utility_net_session_t *session,
    const utility_tls_driver_t *tls_driver
);
void utility_net_session_get_stats(
    const utility_net_session_t *session,
    utility_net_pool_stats_t *out_stats
);
int utility_net_session_lookup_altsvc(
    const utility_net_session_t *session,
    const char *host,
    uint16_t port,
    utility_proto_t *out_proto,
    uint16_t *out_alt_port
);

/* Tier 3 full driver override (pass NULL to restore built-in C89 pthread driver) */
void utility_net_register_driver(const utility_net_driver_t *driver);
const utility_net_driver_t *utility_net_active_driver(void);

/* Global default pluggable TLS 1.3 driver (pass NULL to disable TLS) */
void utility_net_register_tls_driver(const utility_tls_driver_t *tls_driver);
const utility_tls_driver_t *utility_net_active_tls_driver(void);

/* Execute a single HTTP request synchronously */
utility_error_t utility_net_execute(
    utility_net_session_t *session,
    const utility_net_req_t *req,
    utility_net_resp_t *resp
);

/* Execute N HTTP requests concurrently using session's pthread pool or H2 mux */
utility_error_t utility_net_execute_batch(
    utility_net_session_t *session,
    const utility_net_req_t *reqs,
    utility_net_resp_t *resps,
    size_t count
);

/*
 * Distro-blind multithreaded file downloader:
 * Streams each job directly through SHA-256 verification into a temp .part file
 * and atomically renames to dest_path only after EOF flush and checksum pass.
 */
utility_error_t utility_repo_download_multiple(
    const utility_tri_cfg_t *cfg,
    utility_dl_job_t *jobs,
    size_t job_count,
    utility_progress_fn progress_cb,
    void *progress_ctx
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_NET_H */
