/******************************************************************************
- Filename:    utility_http_fsm.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure ANSI C89 transport-agnostic HTTP/1.1 Finite State
               Machine (zero socket syscalls, RFC 9112 chunked/CL/Range/
               redirect hygiene, built on utility_state and utility_stream).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_HTTP_FSM_H
#define ARCH_UTILS_UTILITY_HTTP_FSM_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_state.h"
#include "utility_stream.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_HTTP_LINE_MAX      8192
#define UTILITY_HTTP_LOCATION_MAX  4096
#define UTILITY_HTTP_HOST_MAX       256
#define UTILITY_HTTP_PATH_MAX      4096
#define UTILITY_HTTP_SCHEME_MAX      16
#define UTILITY_HTTP_ALTSVC_MAX     256

/* RFC 7838 Alt-Svc parsed entry (e.g. h3=":443"; ma=2592000, h2c=":8080") */
typedef struct {
    char     proto_id[16];
    char     host[UTILITY_HTTP_HOST_MAX];
    uint16_t port;
    uint32_t max_age_sec;
    int      is_clear;
} utility_http_altsvc_t;

typedef enum {
    UTILITY_HTTP_ST_STATUS_LINE     = 0,
    UTILITY_HTTP_ST_HEADERS         = 1,
    UTILITY_HTTP_ST_BODY_CL         = 2,
    UTILITY_HTTP_ST_BODY_CHUNK_SIZE = 3,
    UTILITY_HTTP_ST_BODY_CHUNK_DATA = 4,
    UTILITY_HTTP_ST_BODY_CHUNK_CRLF = 5,
    UTILITY_HTTP_ST_BODY_TRAILERS   = 6,
    UTILITY_HTTP_ST_BODY_UNTIL_EOF  = 7,
    UTILITY_HTTP_ST_DONE            = 8,
    UTILITY_HTTP_ST_ERROR           = 9
} utility_http_state_t;

/* Structured header representation (scales cleanly to HTTP/2 HPACK & HTTP/3 QPACK) */
typedef struct {
    const char *name;
    const char *value;
} utility_http_header_t;

/* Optional header observer callback: return 0 to continue, non-zero to abort. */
typedef int (*utility_http_header_cb_fn)(
    const char *name,
    const char *value,
    void *ctx
);

/* Parsed URL components (scheme://host[:port]/path) */
typedef struct {
    char     scheme[UTILITY_HTTP_SCHEME_MAX];
    char     host[UTILITY_HTTP_HOST_MAX];
    uint16_t port;
    int      is_https;
    char     path[UTILITY_HTTP_PATH_MAX];
} utility_http_url_t;

typedef struct {
    utility_sm_t              sm;
    int                       http_major;
    int                       http_minor;
    int                       status_code;
    int                       is_head_request;
    int                       has_content_length;
    int                       is_chunked;
    int                       keep_alive;
    int                       has_content_range;
    uint64_t                  range_start;
    uint64_t                  range_end;
    uint64_t                  range_total;
    uint64_t                  content_length;
    uint64_t                  body_bytes_received;
    uint64_t                  chunk_remaining;
    int                       chunk_crlf_pos;
    int                       header_count;
    int                       sink_flushed;
    char                      location[UTILITY_HTTP_LOCATION_MAX];
    char                      alt_svc[UTILITY_HTTP_ALTSVC_MAX];
    int                       has_alt_svc;
    char                      line_buf[UTILITY_HTTP_LINE_MAX];
    size_t                    line_len;
    utility_sink_fn           body_sink;
    void                     *body_sink_ctx;
    utility_http_header_cb_fn header_cb;
    void                     *header_cb_ctx;
    utility_error_t           last_error;
} utility_http_fsm_t;

/* Initialize/reset the HTTP/1.1 response parser FSM. */
void utility_http_fsm_init(
    utility_http_fsm_t *fsm,
    int is_head_request,
    utility_sink_fn body_sink,
    void *body_sink_ctx,
    utility_http_header_cb_fn header_cb,
    void *header_cb_ctx
);

/*
 * Feed an arbitrary slice of wire bytes (safe even at 1 byte per call).
 * Returns UTILITY_SUCCESS on progress/completion, or a negative utility_error_t.
 * Check utility_http_fsm_is_done(fsm) to know when the full message is parsed.
 */
utility_error_t utility_http_fsm_feed(
    utility_http_fsm_t *fsm,
    const void *data,
    size_t len,
    size_t *out_consumed
);

/*
 * Signal transport EOF. Finalizes HTTP/1.0 / Connection: close body streams
 * and flushes body_sink(NULL, 0, ctx). Returns UTILITY_ERR_TRUNCATED if a
 * fixed Content-Length or chunked response ended prematurely.
 */
utility_error_t utility_http_fsm_eof(utility_http_fsm_t *fsm);

int utility_http_fsm_is_done(const utility_http_fsm_t *fsm);
int utility_http_fsm_is_error(const utility_http_fsm_t *fsm);
int utility_http_fsm_is_redirect(const utility_http_fsm_t *fsm);

/* Pure ASCII case-insensitive equality (zero locale/POSIX strings.h dependency). */
int utility_http_ascii_ieq(const char *a, const char *b);

/* Parse http:// or https:// URL into components. */
utility_error_t utility_http_parse_url(const char *url, utility_http_url_t *out);

/* Resolve relative or absolute Location header against base URL. */
utility_error_t utility_http_resolve_redirect(
    const utility_http_url_t *base,
    const char *location,
    utility_http_url_t *out_next,
    int *out_cross_origin
);

/*
 * Returns 1 if header_name is sensitive (Authorization, Proxy-Authorization,
 * Cookie) and MUST be stripped when crossing origins on redirect.
 */
int utility_http_is_sensitive_header(const char *header_name);

/*
 * Format an HTTP/1.1 request into out_buf (with CRLF-injection validation).
 * Optional range_start > 0 emits "Range: bytes=<range_start>-\r\n".
 */
utility_error_t utility_http_format_request(
    char *out_buf,
    size_t out_cap,
    size_t *out_len,
    const char *method,
    const utility_http_url_t *url,
    const utility_http_header_t *extra_headers,
    size_t extra_header_count,
    uint64_t range_start,
    int keep_alive
);

/* Parse RFC 7838 Alt-Svc field value into up to max_out entries. */
utility_error_t utility_http_parse_altsvc(
    const char *header_val,
    uint16_t default_port,
    utility_http_altsvc_t *out,
    size_t max_out,
    size_t *out_count
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_HTTP_FSM_H */
