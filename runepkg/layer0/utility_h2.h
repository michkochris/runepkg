/******************************************************************************
- Filename:    utility_h2.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Layer 0 pure ANSI C89 clean-room HTTP/2 (RFC 9113) binary framing,
               HPACK (RFC 7541) static/Huffman/dynamic codec, and non-blocking
               full-duplex multiplexed stream engine (zero external libraries).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_H2_H
#define ARCH_UTILS_UTILITY_H2_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_http_fsm.h"
#include "utility_net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* RFC 9113 Connection Preface (24 octets) */
#define UTILITY_H2_PREFACE        "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"
#define UTILITY_H2_PREFACE_LEN    24U
#define UTILITY_H2_FRAME_HDR_LEN  9U

/* RFC 9113 Frame Types */
#define UTILITY_H2_FRAME_DATA          0x00U
#define UTILITY_H2_FRAME_HEADERS       0x01U
#define UTILITY_H2_FRAME_PRIORITY      0x02U
#define UTILITY_H2_FRAME_RST_STREAM    0x03U
#define UTILITY_H2_FRAME_SETTINGS      0x04U
#define UTILITY_H2_FRAME_PUSH_PROMISE  0x05U
#define UTILITY_H2_FRAME_PING          0x06U
#define UTILITY_H2_FRAME_GOAWAY        0x07U
#define UTILITY_H2_FRAME_WINDOW_UPDATE 0x08U
#define UTILITY_H2_FRAME_CONTINUATION  0x09U

/* RFC 9113 Frame Flags */
#define UTILITY_H2_FLAG_END_STREAM     0x01U
#define UTILITY_H2_FLAG_ACK            0x01U
#define UTILITY_H2_FLAG_END_HEADERS    0x04U
#define UTILITY_H2_FLAG_PADDED         0x08U
#define UTILITY_H2_FLAG_PRIORITY       0x20U

/* RFC 9113 Settings Identifiers */
#define UTILITY_H2_SET_HEADER_TABLE_SIZE      0x01U
#define UTILITY_H2_SET_ENABLE_PUSH            0x02U
#define UTILITY_H2_SET_MAX_CONCURRENT_STREAMS 0x03U
#define UTILITY_H2_SET_INITIAL_WINDOW_SIZE    0x04U
#define UTILITY_H2_SET_MAX_FRAME_SIZE         0x05U
#define UTILITY_H2_SET_MAX_HEADER_LIST_SIZE   0x06U

/* Security & Concurrency Caps */
#define UTILITY_H2_DEFAULT_MAX_CONCURRENT     16U
#define UTILITY_H2_MAX_ACTIVE_STREAMS         32U
#define UTILITY_H2_DEFAULT_WINDOW_SIZE        65535U
#define UTILITY_H2_DEFAULT_MAX_FRAME_SIZE     16384U
#define UTILITY_H2_HPACK_DEFAULT_MAX_TABLE    4096U
#define UTILITY_H2_HPACK_MAX_ENTRIES          128U
#define UTILITY_H2_HPACK_NAME_MAX             128U
#define UTILITY_H2_HPACK_VAL_MAX              1024U

/* Parsed 9-byte HTTP/2 Frame Header */
typedef struct {
    uint32_t length;
    uint8_t  type;
    uint8_t  flags;
    uint32_t stream_id;
} utility_h2_frame_hdr_t;

/* RFC 7541 HPACK Dynamic Table Entry (FIFO oldest-first eviction) */
typedef struct {
    char   name[UTILITY_H2_HPACK_NAME_MAX];
    char   value[UTILITY_H2_HPACK_VAL_MAX];
    size_t name_len;
    size_t value_len;
    size_t entry_size; /* name_len + value_len + 32 per RFC 7541 §4.1 */
} utility_hpack_entry_t;

/* RFC 7541 HPACK Codec Context */
typedef struct {
    utility_hpack_entry_t entries[UTILITY_H2_HPACK_MAX_ENTRIES];
    size_t                count;
    size_t                cur_size;
    size_t                max_size;
    size_t                hard_cap;
} utility_hpack_t;

/* Callback for decoded HPACK header pairs */
typedef int (*utility_hpack_field_cb_fn)(
    const char *name,
    const char *value,
    void *ctx
);

/* Single request item submitted to the HTTP/2 multiplexer */
typedef struct {
    const utility_net_req_t *req;
    utility_http_url_t       url;
    const char              *method;
    int                      strip_sensitive;
    utility_net_resp_t      *resp;
    /* Redirect capture populated if peer responds with 3xx + location */
    char                     location[UTILITY_HTTP_LOCATION_MAX];
    char                     alt_svc[UTILITY_HTTP_ALTSVC_MAX];
    int                      has_alt_svc;
    uint32_t                 assigned_stream_id;
} utility_h2_req_item_t;

/* Frame Header Wire Helpers */
void utility_h2_encode_frame_hdr(
    unsigned char out[UTILITY_H2_FRAME_HDR_LEN],
    const utility_h2_frame_hdr_t *hdr
);
void utility_h2_decode_frame_hdr(
    const unsigned char in[UTILITY_H2_FRAME_HDR_LEN],
    utility_h2_frame_hdr_t *out
);

/* RFC 7541 HPACK API */
void utility_hpack_init(utility_hpack_t *ctx, size_t max_table_size);
void utility_hpack_set_max_size(utility_hpack_t *ctx, size_t new_max_size);
utility_error_t utility_hpack_dynamic_insert(
    utility_hpack_t *ctx,
    const char *name,
    size_t name_len,
    const char *value,
    size_t value_len
);
utility_error_t utility_hpack_lookup(
    const utility_hpack_t *ctx,
    size_t index,
    const char **out_name,
    const char **out_value
);
utility_error_t utility_hpack_huffman_decode(
    const unsigned char *src,
    size_t src_len,
    char *dst,
    size_t dst_cap,
    size_t *out_len
);
utility_error_t utility_hpack_encode_request(
    const char *method,
    const utility_http_url_t *url,
    const utility_http_header_t *extra_headers,
    size_t extra_count,
    int strip_sensitive,
    uint64_t range_start,
    unsigned char *out_buf,
    size_t out_cap,
    size_t *out_len
);
utility_error_t utility_hpack_decode_block(
    utility_hpack_t *ctx,
    const unsigned char *block,
    size_t block_len,
    utility_hpack_field_cb_fn cb,
    void *cb_ctx
);

/*
 * Execute a batch of 1..N requests over a single non-blocking HTTP/2 transport
 * (either cleartext h2c TCP or TLS ALPN h2). Enforces peer
 * SETTINGS_MAX_CONCURRENT_STREAMS pacing (default 16) and full-duplex
 * POLLIN | POLLOUT non-blocking I/O.
 */
utility_error_t utility_h2_execute_batch(
    utility_net_io_t *io,
    utility_h2_req_item_t *items,
    size_t count,
    int io_timeout_ms,
    uint32_t *out_peak_concurrent
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_H2_H */
