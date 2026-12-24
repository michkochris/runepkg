/******************************************************************************
- Filename:    utility_h3.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Layer 0 pure ANSI C89 clean-room QUIC (RFC 9000), HTTP/3
               (RFC 9114), and QPACK (RFC 9204) wire framing codecs with strict
               C89 62-bit VLQ representation (zero long long / ULL, zero
               external shared libraries).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_H3_H
#define ARCH_UTILS_UTILITY_H3_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_http_fsm.h"
#include "utility_h2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* RFC 9000 QUIC Constants */
#define UTILITY_QUIC_VERSION_1          0x00000001UL
#define UTILITY_QUIC_MAX_CID_LEN        20U
#define UTILITY_QUIC_U62_MAX_HI         0x3FFFFFFFUL
#define UTILITY_QUIC_U62_MAX_LO         0xFFFFFFFFUL

#define UTILITY_QUIC_PKT_INITIAL        0U
#define UTILITY_QUIC_PKT_0RTT           1U
#define UTILITY_QUIC_PKT_HANDSHAKE      2U
#define UTILITY_QUIC_PKT_RETRY          3U

#define UTILITY_QUIC_STREAM_FLAG_FIN    0x01U
#define UTILITY_QUIC_STREAM_FLAG_LEN    0x02U
#define UTILITY_QUIC_STREAM_FLAG_OFF    0x04U

/* RFC 9114 HTTP/3 Frame Types */
#define UTILITY_H3_FRAME_DATA           0x00UL
#define UTILITY_H3_FRAME_HEADERS        0x01UL
#define UTILITY_H3_FRAME_CANCEL_PUSH    0x03UL
#define UTILITY_H3_FRAME_SETTINGS       0x04UL
#define UTILITY_H3_FRAME_PUSH_PROMISE   0x05UL
#define UTILITY_H3_FRAME_GOAWAY         0x07UL
#define UTILITY_H3_FRAME_MAX_PUSH_ID    0x0DUL

/* RFC 9114 Unidirectional Stream Types */
#define UTILITY_H3_STREAM_CONTROL       0x00UL
#define UTILITY_H3_STREAM_PUSH          0x01UL
#define UTILITY_H3_STREAM_QPACK_ENC     0x02UL
#define UTILITY_H3_STREAM_QPACK_DEC     0x03UL

/* RFC 9114 / RFC 9204 HTTP/3 Settings Identifiers */
#define UTILITY_H3_SET_QPACK_MAX_TABLE_CAPACITY 0x01UL
#define UTILITY_H3_SET_MAX_FIELD_SECTION_SIZE   0x06UL
#define UTILITY_H3_SET_QPACK_BLOCKED_STREAMS    0x07UL

/*
 * Guardrail 3: Strict ISO C89 62-bit unsigned integer pair (zero long long / ULL).
 * Safe on both 32-bit ILP32 and 64-bit LP64 under -std=c89 -Wpedantic -Werror.
 */
typedef struct {
    uint32_t hi; /* upper 30 bits (bits 61..32, max 0x3FFFFFFFUL) */
    uint32_t lo; /* lower 32 bits (bits 31..0) */
} utility_quic_u62_t;

typedef struct {
    int           is_long_header;
    uint8_t       long_pkt_type;
    uint32_t      version;
    uint8_t       dcid[UTILITY_QUIC_MAX_CID_LEN];
    size_t        dcid_len;
    uint8_t       scid[UTILITY_QUIC_MAX_CID_LEN];
    size_t        scid_len;
    int           spin_bit;
    int           key_phase;
} utility_quic_pkt_hdr_t;

typedef struct {
    utility_quic_u62_t stream_id;
    int                has_offset;
    utility_quic_u62_t offset;
    int                has_length;
    utility_quic_u62_t length;
    int                fin;
    const unsigned char *payload;
    size_t             payload_len;
} utility_quic_stream_frame_t;

typedef struct {
    utility_quic_u62_t type;
    utility_quic_u62_t length;
} utility_h3_frame_hdr_t;

typedef struct {
    utility_quic_u62_t qpack_max_table_capacity;
    utility_quic_u62_t max_field_section_size;
    utility_quic_u62_t qpack_blocked_streams;
    int                has_qpack_max_table;
    int                has_max_field_section;
    int                has_qpack_blocked;
} utility_h3_settings_t;

/* 62-bit VLQ Helpers (RFC 9000 §16) */
utility_quic_u62_t utility_quic_u62_make(uint32_t hi, uint32_t lo);
int utility_quic_u62_eq(utility_quic_u62_t a, utility_quic_u62_t b);
size_t utility_quic_vlq_encoded_len(utility_quic_u62_t v);
utility_error_t utility_quic_vlq_encode(
    utility_quic_u62_t v,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_quic_vlq_decode(
    const unsigned char *in,
    size_t in_len,
    utility_quic_u62_t *out_val,
    size_t *out_consumed
);

/* QUIC Packet Header & STREAM Frame Codecs (RFC 9000 §17 & §19.8) */
utility_error_t utility_quic_pkt_hdr_encode(
    const utility_quic_pkt_hdr_t *hdr,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_quic_pkt_hdr_decode(
    const unsigned char *in,
    size_t in_len,
    size_t expected_short_dcid_len,
    utility_quic_pkt_hdr_t *out,
    size_t *out_consumed
);
utility_error_t utility_quic_stream_frame_encode(
    const utility_quic_stream_frame_t *sf,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_quic_stream_frame_decode(
    const unsigned char *in,
    size_t in_len,
    utility_quic_stream_frame_t *out,
    size_t *out_consumed
);

/* HTTP/3 Frame & SETTINGS / GOAWAY Codecs (RFC 9114 §7) */
utility_error_t utility_h3_frame_hdr_encode(
    const utility_h3_frame_hdr_t *hdr,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_h3_frame_hdr_decode(
    const unsigned char *in,
    size_t in_len,
    utility_h3_frame_hdr_t *out,
    size_t *out_consumed
);
utility_error_t utility_h3_settings_encode(
    const utility_h3_settings_t *settings,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_h3_settings_decode(
    const unsigned char *payload,
    size_t payload_len,
    utility_h3_settings_t *out
);
utility_error_t utility_h3_goaway_encode(
    utility_quic_u62_t stream_or_push_id,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
);
utility_error_t utility_h3_goaway_decode(
    const unsigned char *payload,
    size_t payload_len,
    utility_quic_u62_t *out_id
);

/* QPACK Static + Literal Codec (RFC 9204, Zero-Dynamic-Table Mode) */
utility_error_t utility_qpack_static_lookup(
    size_t index,
    const char **out_name,
    const char **out_value
);
utility_error_t utility_qpack_encode_headers(
    const utility_http_header_t *headers,
    size_t header_count,
    unsigned char *out_buf,
    size_t out_cap,
    size_t *out_len
);
utility_error_t utility_qpack_decode_headers(
    const unsigned char *block,
    size_t block_len,
    utility_hpack_field_cb_fn cb,
    void *cb_ctx
);

/* Non-Blocking POSIX UDP Socket Helpers for QUIC Transport Integration */
int utility_h3_udp_connect(const char *host, uint16_t port);
long utility_h3_udp_send(int fd, const void *buf, size_t len, int timeout_ms);
long utility_h3_udp_recv(int fd, void *buf, size_t cap, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_H3_H */
