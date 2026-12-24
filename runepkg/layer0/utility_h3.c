/******************************************************************************
- Filename:    utility_h3.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Layer 0 pure ANSI C89 clean-room QUIC (RFC 9000) 62-bit VLQ &
               packet/stream framing, HTTP/3 (RFC 9114) frame codec, QPACK
               (RFC 9204) static/literal header codec, and non-blocking UDP
               datagram helpers (zero long long / ULL, zero external libs).
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_h3.h"

#include <sys/socket.h>
#include <netdb.h>
#include <poll.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* --- RFC 9000 §16: Strict C89 62-Bit Variable-Length Integer Codec --- */

utility_quic_u62_t utility_quic_u62_make(uint32_t hi, uint32_t lo) {
    utility_quic_u62_t v;
    v.hi = hi;
    v.lo = lo;
    return v;
}

int utility_quic_u62_eq(utility_quic_u62_t a, utility_quic_u62_t b) {
    return (a.hi == b.hi && a.lo == b.lo) ? 1 : 0;
}

size_t utility_quic_vlq_encoded_len(utility_quic_u62_t v) {
    if (v.hi > UTILITY_QUIC_U62_MAX_HI) {
        return 0;
    }
    if (v.hi == 0) {
        if (v.lo <= 63UL) {
            return 1U;
        }
        if (v.lo <= 16383UL) {
            return 2U;
        }
        if (v.lo <= 1073741823UL) {
            return 4U;
        }
    }
    return 8U;
}

utility_error_t utility_quic_vlq_encode(
    utility_quic_u62_t v,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    size_t need;

    if (out_written) {
        *out_written = 0;
    }
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    need = utility_quic_vlq_encoded_len(v);
    if (need == 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    if (out_cap < need) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (need == 1U) {
        out[0] = (unsigned char)(v.lo & 0x3FUL);
    } else if (need == 2U) {
        out[0] = (unsigned char)(0x40U | ((v.lo >> 8) & 0x3FUL));
        out[1] = (unsigned char)(v.lo & 0xFFUL);
    } else if (need == 4U) {
        out[0] = (unsigned char)(0x80U | ((v.lo >> 24) & 0x3FUL));
        out[1] = (unsigned char)((v.lo >> 16) & 0xFFUL);
        out[2] = (unsigned char)((v.lo >> 8) & 0xFFUL);
        out[3] = (unsigned char)(v.lo & 0xFFUL);
    } else {
        out[0] = (unsigned char)(0xC0U | ((v.hi >> 24) & 0x3FUL));
        out[1] = (unsigned char)((v.hi >> 16) & 0xFFUL);
        out[2] = (unsigned char)((v.hi >> 8) & 0xFFUL);
        out[3] = (unsigned char)(v.hi & 0xFFUL);
        out[4] = (unsigned char)((v.lo >> 24) & 0xFFUL);
        out[5] = (unsigned char)((v.lo >> 16) & 0xFFUL);
        out[6] = (unsigned char)((v.lo >> 8) & 0xFFUL);
        out[7] = (unsigned char)(v.lo & 0xFFUL);
    }

    if (out_written) {
        *out_written = need;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_quic_vlq_decode(
    const unsigned char *in,
    size_t in_len,
    utility_quic_u62_t *out_val,
    size_t *out_consumed
) {
    unsigned int prefix;
    size_t need;
    utility_quic_u62_t v;

    if (out_consumed) {
        *out_consumed = 0;
    }
    if (!in || !out_val) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (in_len < 1U) {
        return UTILITY_ERR_TRUNCATED;
    }

    prefix = (unsigned int)((in[0] >> 6) & 0x03U);
    need = (size_t)1U << prefix;
    if (in_len < need) {
        return UTILITY_ERR_TRUNCATED;
    }

    v.hi = 0;
    v.lo = 0;
    if (need == 1U) {
        v.lo = (uint32_t)(in[0] & 0x3FU);
    } else if (need == 2U) {
        v.lo = (((uint32_t)(in[0] & 0x3FU)) << 8) | (uint32_t)in[1];
    } else if (need == 4U) {
        v.lo = (((uint32_t)(in[0] & 0x3FU)) << 24) |
               ((uint32_t)in[1] << 16) |
               ((uint32_t)in[2] << 8) |
               (uint32_t)in[3];
    } else {
        v.hi = (((uint32_t)(in[0] & 0x3FU)) << 24) |
               ((uint32_t)in[1] << 16) |
               ((uint32_t)in[2] << 8) |
               (uint32_t)in[3];
        v.lo = ((uint32_t)in[4] << 24) |
               ((uint32_t)in[5] << 16) |
               ((uint32_t)in[6] << 8) |
               (uint32_t)in[7];
    }

    *out_val = v;
    if (out_consumed) {
        *out_consumed = need;
    }
    return UTILITY_SUCCESS;
}

/* --- RFC 9000 §17 & §19.8: QUIC Packet Header & STREAM Frame Codecs --- */

utility_error_t utility_quic_pkt_hdr_encode(
    const utility_quic_pkt_hdr_t *hdr,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    size_t pos = 0;

    if (out_written) {
        *out_written = 0;
    }
    if (!hdr || !out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (hdr->dcid_len > UTILITY_QUIC_MAX_CID_LEN || hdr->scid_len > UTILITY_QUIC_MAX_CID_LEN) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    if (hdr->is_long_header) {
        size_t need = 1U + 4U + 1U + hdr->dcid_len + 1U + hdr->scid_len;
        if (out_cap < need) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        /* Header Form (1) | Fixed Bit (1) | Long Packet Type (2) | Type-Specific (4) */
        out[pos++] = (unsigned char)(0xC0U | (((unsigned int)hdr->long_pkt_type & 0x03U) << 4));
        out[pos++] = (unsigned char)((hdr->version >> 24) & 0xFFUL);
        out[pos++] = (unsigned char)((hdr->version >> 16) & 0xFFUL);
        out[pos++] = (unsigned char)((hdr->version >> 8) & 0xFFUL);
        out[pos++] = (unsigned char)(hdr->version & 0xFFUL);
        out[pos++] = (unsigned char)hdr->dcid_len;
        if (hdr->dcid_len > 0) {
            memcpy(out + pos, hdr->dcid, hdr->dcid_len);
            pos += hdr->dcid_len;
        }
        out[pos++] = (unsigned char)hdr->scid_len;
        if (hdr->scid_len > 0) {
            memcpy(out + pos, hdr->scid, hdr->scid_len);
            pos += hdr->scid_len;
        }
    } else {
        size_t need = 1U + hdr->dcid_len;
        unsigned char first = 0x40U; /* Header Form (0) | Fixed Bit (1) */
        if (out_cap < need) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        if (hdr->spin_bit) {
            first |= 0x20U;
        }
        if (hdr->key_phase) {
            first |= 0x04U;
        }
        out[pos++] = first;
        if (hdr->dcid_len > 0) {
            memcpy(out + pos, hdr->dcid, hdr->dcid_len);
            pos += hdr->dcid_len;
        }
    }

    if (out_written) {
        *out_written = pos;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_quic_pkt_hdr_decode(
    const unsigned char *in,
    size_t in_len,
    size_t expected_short_dcid_len,
    utility_quic_pkt_hdr_t *out,
    size_t *out_consumed
) {
    size_t pos = 0;
    unsigned char first;

    if (out_consumed) {
        *out_consumed = 0;
    }
    if (!in || !out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (in_len < 1U) {
        return UTILITY_ERR_TRUNCATED;
    }

    memset(out, 0, sizeof(*out));
    first = in[pos++];
    if ((first & 0x40U) == 0) {
        /* RFC 9000 §17.2/17.3 Fixed Bit must be 1 for QUIC v1 */
        return UTILITY_ERR_PROTOCOL;
    }

    if (first & 0x80U) {
        size_t dlen;
        size_t slen;
        if (in_len < 7U) {
            return UTILITY_ERR_TRUNCATED;
        }
        out->is_long_header = 1;
        out->long_pkt_type = (uint8_t)((first >> 4) & 0x03U);
        out->version = ((uint32_t)in[pos] << 24) |
                       ((uint32_t)in[pos + 1U] << 16) |
                       ((uint32_t)in[pos + 2U] << 8) |
                       (uint32_t)in[pos + 3U];
        pos += 4U;

        dlen = (size_t)in[pos++];
        if (dlen > UTILITY_QUIC_MAX_CID_LEN) {
            return UTILITY_ERR_PROTOCOL;
        }
        if (pos + dlen + 1U > in_len) {
            return UTILITY_ERR_TRUNCATED;
        }
        out->dcid_len = dlen;
        if (dlen > 0) {
            memcpy(out->dcid, in + pos, dlen);
            pos += dlen;
        }

        slen = (size_t)in[pos++];
        if (slen > UTILITY_QUIC_MAX_CID_LEN) {
            return UTILITY_ERR_PROTOCOL;
        }
        if (pos + slen > in_len) {
            return UTILITY_ERR_TRUNCATED;
        }
        out->scid_len = slen;
        if (slen > 0) {
            memcpy(out->scid, in + pos, slen);
            pos += slen;
        }
    } else {
        if (expected_short_dcid_len > UTILITY_QUIC_MAX_CID_LEN) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        if (pos + expected_short_dcid_len > in_len) {
            return UTILITY_ERR_TRUNCATED;
        }
        out->is_long_header = 0;
        out->spin_bit = (first & 0x20U) ? 1 : 0;
        out->key_phase = (first & 0x04U) ? 1 : 0;
        out->dcid_len = expected_short_dcid_len;
        if (expected_short_dcid_len > 0) {
            memcpy(out->dcid, in + pos, expected_short_dcid_len);
            pos += expected_short_dcid_len;
        }
    }

    if (out_consumed) {
        *out_consumed = pos;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_quic_stream_frame_encode(
    const utility_quic_stream_frame_t *sf,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    unsigned char ftype = 0x08U;
    size_t pos = 0;
    size_t w = 0;
    utility_error_t rc;

    if (out_written) {
        *out_written = 0;
    }
    if (!sf || !out || (!sf->payload && sf->payload_len > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (out_cap < 1U) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (sf->has_offset) ftype |= UTILITY_QUIC_STREAM_FLAG_OFF;
    if (sf->has_length) ftype |= UTILITY_QUIC_STREAM_FLAG_LEN;
    if (sf->fin)        ftype |= UTILITY_QUIC_STREAM_FLAG_FIN;
    out[pos++] = ftype;

    rc = utility_quic_vlq_encode(sf->stream_id, out + pos, out_cap - pos, &w);
    if (rc != UTILITY_SUCCESS) return rc;
    pos += w;

    if (sf->has_offset) {
        rc = utility_quic_vlq_encode(sf->offset, out + pos, out_cap - pos, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += w;
    }

    if (sf->has_length) {
        utility_quic_u62_t len_v = utility_quic_u62_make(0, (uint32_t)sf->payload_len);
        rc = utility_quic_vlq_encode(len_v, out + pos, out_cap - pos, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += w;
    }

    if (sf->payload_len > out_cap - pos) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    if (sf->payload_len > 0) {
        memcpy(out + pos, sf->payload, sf->payload_len);
        pos += sf->payload_len;
    }

    if (out_written) {
        *out_written = pos;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_quic_stream_frame_decode(
    const unsigned char *in,
    size_t in_len,
    utility_quic_stream_frame_t *out,
    size_t *out_consumed
) {
    unsigned char ftype;
    size_t pos = 0;
    size_t cons = 0;
    utility_error_t rc;

    if (out_consumed) {
        *out_consumed = 0;
    }
    if (!in || !out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (in_len < 1U) {
        return UTILITY_ERR_TRUNCATED;
    }

    ftype = in[pos++];
    if ((ftype & 0xF8U) != 0x08U) {
        return UTILITY_ERR_PROTOCOL;
    }

    memset(out, 0, sizeof(*out));
    out->fin = (ftype & UTILITY_QUIC_STREAM_FLAG_FIN) ? 1 : 0;
    out->has_length = (ftype & UTILITY_QUIC_STREAM_FLAG_LEN) ? 1 : 0;
    out->has_offset = (ftype & UTILITY_QUIC_STREAM_FLAG_OFF) ? 1 : 0;

    rc = utility_quic_vlq_decode(in + pos, in_len - pos, &out->stream_id, &cons);
    if (rc != UTILITY_SUCCESS) return rc;
    pos += cons;

    if (out->has_offset) {
        rc = utility_quic_vlq_decode(in + pos, in_len - pos, &out->offset, &cons);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += cons;
    }

    if (out->has_length) {
        rc = utility_quic_vlq_decode(in + pos, in_len - pos, &out->length, &cons);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += cons;
        if (out->length.hi != 0 || (size_t)out->length.lo > in_len - pos) {
            return UTILITY_ERR_TRUNCATED;
        }
        out->payload_len = (size_t)out->length.lo;
    } else {
        out->payload_len = in_len - pos;
        out->length = utility_quic_u62_make(0, (uint32_t)out->payload_len);
    }

    out->payload = in + pos;
    pos += out->payload_len;

    if (out_consumed) {
        *out_consumed = pos;
    }
    return UTILITY_SUCCESS;
}

/* --- RFC 9114 §7: HTTP/3 Frame Header, SETTINGS, and GOAWAY Codecs --- */

utility_error_t utility_h3_frame_hdr_encode(
    const utility_h3_frame_hdr_t *hdr,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    size_t w1 = 0;
    size_t w2 = 0;
    utility_error_t rc;

    if (out_written) *out_written = 0;
    if (!hdr || !out) return UTILITY_ERROR_NULL_POINTER;

    rc = utility_quic_vlq_encode(hdr->type, out, out_cap, &w1);
    if (rc != UTILITY_SUCCESS) return rc;
    rc = utility_quic_vlq_encode(hdr->length, out + w1, out_cap - w1, &w2);
    if (rc != UTILITY_SUCCESS) return rc;

    if (out_written) *out_written = w1 + w2;
    return UTILITY_SUCCESS;
}

utility_error_t utility_h3_frame_hdr_decode(
    const unsigned char *in,
    size_t in_len,
    utility_h3_frame_hdr_t *out,
    size_t *out_consumed
) {
    size_t c1 = 0;
    size_t c2 = 0;
    utility_error_t rc;

    if (out_consumed) *out_consumed = 0;
    if (!in || !out) return UTILITY_ERROR_NULL_POINTER;

    rc = utility_quic_vlq_decode(in, in_len, &out->type, &c1);
    if (rc != UTILITY_SUCCESS) return rc;
    rc = utility_quic_vlq_decode(in + c1, in_len - c1, &out->length, &c2);
    if (rc != UTILITY_SUCCESS) return rc;

    if (out_consumed) *out_consumed = c1 + c2;
    return UTILITY_SUCCESS;
}

utility_error_t utility_h3_settings_encode(
    const utility_h3_settings_t *settings,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    unsigned char payload[64];
    size_t plen = 0;
    size_t w = 0;
    size_t hw = 0;
    utility_h3_frame_hdr_t fhdr;
    utility_error_t rc;

    if (out_written) *out_written = 0;
    if (!settings || !out) return UTILITY_ERROR_NULL_POINTER;

    if (settings->has_qpack_max_table) {
        rc = utility_quic_vlq_encode(utility_quic_u62_make(0, UTILITY_H3_SET_QPACK_MAX_TABLE_CAPACITY), payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
        rc = utility_quic_vlq_encode(settings->qpack_max_table_capacity, payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
    }
    if (settings->has_max_field_section) {
        rc = utility_quic_vlq_encode(utility_quic_u62_make(0, UTILITY_H3_SET_MAX_FIELD_SECTION_SIZE), payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
        rc = utility_quic_vlq_encode(settings->max_field_section_size, payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
    }
    if (settings->has_qpack_blocked) {
        rc = utility_quic_vlq_encode(utility_quic_u62_make(0, UTILITY_H3_SET_QPACK_BLOCKED_STREAMS), payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
        rc = utility_quic_vlq_encode(settings->qpack_blocked_streams, payload + plen, sizeof(payload) - plen, &w);
        if (rc != UTILITY_SUCCESS) return rc;
        plen += w;
    }

    fhdr.type = utility_quic_u62_make(0, UTILITY_H3_FRAME_SETTINGS);
    fhdr.length = utility_quic_u62_make(0, (uint32_t)plen);
    rc = utility_h3_frame_hdr_encode(&fhdr, out, out_cap, &hw);
    if (rc != UTILITY_SUCCESS) return rc;
    if (plen > out_cap - hw) return UTILITY_ERROR_BUFFER_OVERFLOW;
    if (plen > 0) {
        memcpy(out + hw, payload, plen);
    }
    if (out_written) *out_written = hw + plen;
    return UTILITY_SUCCESS;
}

utility_error_t utility_h3_settings_decode(
    const unsigned char *payload,
    size_t payload_len,
    utility_h3_settings_t *out
) {
    size_t pos = 0;

    if (!out || (!payload && payload_len > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(out, 0, sizeof(*out));

    while (pos < payload_len) {
        utility_quic_u62_t id;
        utility_quic_u62_t val;
        size_t c1 = 0;
        size_t c2 = 0;
        utility_error_t rc;

        rc = utility_quic_vlq_decode(payload + pos, payload_len - pos, &id, &c1);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += c1;

        rc = utility_quic_vlq_decode(payload + pos, payload_len - pos, &val, &c2);
        if (rc != UTILITY_SUCCESS) return rc;
        pos += c2;

        /* RFC 9114 §7.2.4.1 forbids HTTP/2 settings 0x02, 0x03, 0x04, 0x05 */
        if (id.hi == 0 && (id.lo == 0x02UL || id.lo == 0x03UL || id.lo == 0x04UL || id.lo == 0x05UL)) {
            return UTILITY_ERR_PROTOCOL;
        }

        if (id.hi == 0 && id.lo == UTILITY_H3_SET_QPACK_MAX_TABLE_CAPACITY) {
            out->qpack_max_table_capacity = val;
            out->has_qpack_max_table = 1;
        } else if (id.hi == 0 && id.lo == UTILITY_H3_SET_MAX_FIELD_SECTION_SIZE) {
            out->max_field_section_size = val;
            out->has_max_field_section = 1;
        } else if (id.hi == 0 && id.lo == UTILITY_H3_SET_QPACK_BLOCKED_STREAMS) {
            out->qpack_blocked_streams = val;
            out->has_qpack_blocked = 1;
        }
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_h3_goaway_encode(
    utility_quic_u62_t stream_or_push_id,
    unsigned char *out,
    size_t out_cap,
    size_t *out_written
) {
    unsigned char id_buf[8];
    size_t id_len = 0;
    size_t hw = 0;
    utility_h3_frame_hdr_t fhdr;
    utility_error_t rc;

    if (out_written) *out_written = 0;
    if (!out) return UTILITY_ERROR_NULL_POINTER;

    rc = utility_quic_vlq_encode(stream_or_push_id, id_buf, sizeof(id_buf), &id_len);
    if (rc != UTILITY_SUCCESS) return rc;

    fhdr.type = utility_quic_u62_make(0, UTILITY_H3_FRAME_GOAWAY);
    fhdr.length = utility_quic_u62_make(0, (uint32_t)id_len);
    rc = utility_h3_frame_hdr_encode(&fhdr, out, out_cap, &hw);
    if (rc != UTILITY_SUCCESS) return rc;
    if (id_len > out_cap - hw) return UTILITY_ERROR_BUFFER_OVERFLOW;
    memcpy(out + hw, id_buf, id_len);
    if (out_written) *out_written = hw + id_len;
    return UTILITY_SUCCESS;
}

utility_error_t utility_h3_goaway_decode(
    const unsigned char *payload,
    size_t payload_len,
    utility_quic_u62_t *out_id
) {
    size_t cons = 0;
    utility_error_t rc;

    if (!payload || !out_id) return UTILITY_ERROR_NULL_POINTER;
    rc = utility_quic_vlq_decode(payload, payload_len, out_id, &cons);
    if (rc != UTILITY_SUCCESS) return rc;
    if (cons != payload_len) return UTILITY_ERR_PROTOCOL;
    return UTILITY_SUCCESS;
}

/* --- RFC 9204 Appendix A: QPACK Static Table (99 Entries, 0..98) --- */

typedef struct {
    const char *name;
    const char *value;
} qpack_static_t;

static const qpack_static_t g_qpack_static[99] = {
    { ":authority", "" },
    { ":path", "/" },
    { "age", "0" },
    { "content-disposition", "" },
    { "content-length", "0" },
    { "cookie", "" },
    { "date", "" },
    { "etag", "" },
    { "if-modified-since", "" },
    { "if-none-match", "" },
    { "last-modified", "" },
    { "link", "" },
    { "location", "" },
    { "referer", "" },
    { "set-cookie", "" },
    { ":method", "CONNECT" },
    { ":method", "DELETE" },
    { ":method", "GET" },
    { ":method", "HEAD" },
    { ":method", "OPTIONS" },
    { ":method", "POST" },
    { ":method", "PUT" },
    { ":scheme", "http" },
    { ":scheme", "https" },
    { ":status", "103" },
    { ":status", "200" },
    { ":status", "304" },
    { ":status", "404" },
    { ":status", "503" },
    { "accept", "*/*" },
    { "accept", "application/dns-message" },
    { "accept-encoding", "gzip, deflate, br" },
    { "accept-ranges", "bytes" },
    { "access-control-allow-headers", "cache-control" },
    { "access-control-allow-headers", "content-type" },
    { "access-control-allow-origin", "*" },
    { "cache-control", "max-age=0" },
    { "cache-control", "max-age=2592000" },
    { "cache-control", "max-age=604800" },
    { "cache-control", "no-cache" },
    { "cache-control", "no-store" },
    { "cache-control", "public, max-age=31536000" },
    { "content-encoding", "br" },
    { "content-encoding", "gzip" },
    { "content-type", "application/dns-message" },
    { "content-type", "application/javascript" },
    { "content-type", "application/json" },
    { "content-type", "application/x-www-form-urlencoded" },
    { "content-type", "image/gif" },
    { "content-type", "image/jpeg" },
    { "content-type", "image/png" },
    { "content-type", "text/css" },
    { "content-type", "text/html; charset=utf-8" },
    { "content-type", "text/plain" },
    { "content-type", "text/plain;charset=utf-8" },
    { "range", "bytes=0-" },
    { "strict-transport-security", "max-age=31536000" },
    { "strict-transport-security", "max-age=31536000; includesubdomains" },
    { "strict-transport-security", "max-age=31536000; includesubdomains; preload" },
    { "vary", "accept-encoding" },
    { "vary", "origin" },
    { "x-content-type-options", "nosniff" },
    { "x-xss-protection", "1; mode=block" },
    { ":status", "100" },
    { ":status", "204" },
    { ":status", "206" },
    { ":status", "302" },
    { ":status", "400" },
    { ":status", "403" },
    { ":status", "421" },
    { ":status", "425" },
    { ":status", "500" },
    { "accept-language", "" },
    { "access-control-allow-credentials", "FALSE" },
    { "access-control-allow-credentials", "TRUE" },
    { "access-control-allow-headers", "*" },
    { "access-control-allow-methods", "get" },
    { "access-control-allow-methods", "get, post, options" },
    { "access-control-allow-methods", "options" },
    { "access-control-expose-headers", "content-length" },
    { "access-control-request-headers", "content-type" },
    { "access-control-request-method", "get" },
    { "access-control-request-method", "post" },
    { "alt-svc", "clear" },
    { "authorization", "" },
    { "content-security-policy", "script-src 'none'; object-src 'none'; base-uri 'none'" },
    { "early-data", "1" },
    { "expect-ct", "" },
    { "forwarded", "" },
    { "if-range", "" },
    { "origin", "" },
    { "purpose", "prefetch" },
    { "server", "" },
    { "timing-allow-origin", "*" },
    { "upgrade-insecure-requests", "1" },
    { "user-agent", "" },
    { "x-forwarded-for", "" },
    { "x-frame-options", "deny" },
    { "x-frame-options", "sameorigin" }
};

utility_error_t utility_qpack_static_lookup(
    size_t index,
    const char **out_name,
    const char **out_value
) {
    if (index >= 99U) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (out_name)  *out_name  = g_qpack_static[index].name;
    if (out_value) *out_value = g_qpack_static[index].value;
    return UTILITY_SUCCESS;
}

static utility_error_t qpack_enc_int(
    unsigned char *buf,
    size_t cap,
    size_t *io_pos,
    unsigned char prefix_mask,
    unsigned int nbits,
    size_t val
) {
    size_t max_p = ((size_t)1U << nbits) - 1U;
    if (*io_pos >= cap) return UTILITY_ERROR_BUFFER_OVERFLOW;
    if (val < max_p) {
        buf[(*io_pos)++] = (unsigned char)(prefix_mask | (unsigned char)val);
        return UTILITY_SUCCESS;
    }
    buf[(*io_pos)++] = (unsigned char)(prefix_mask | (unsigned char)max_p);
    val -= max_p;
    while (val >= 128U) {
        if (*io_pos >= cap) return UTILITY_ERROR_BUFFER_OVERFLOW;
        buf[(*io_pos)++] = (unsigned char)((val & 0x7FU) | 0x80U);
        val >>= 7;
    }
    if (*io_pos >= cap) return UTILITY_ERROR_BUFFER_OVERFLOW;
    buf[(*io_pos)++] = (unsigned char)val;
    return UTILITY_SUCCESS;
}

static utility_error_t qpack_dec_int(
    const unsigned char *buf,
    size_t len,
    size_t *io_pos,
    unsigned int nbits,
    size_t *out_val
) {
    size_t max_p = ((size_t)1U << nbits) - 1U;
    size_t val;
    unsigned int shift = 0;

    if (*io_pos >= len || nbits < 1U || nbits > 8U) {
        return UTILITY_ERR_PROTOCOL;
    }
    val = (size_t)(buf[(*io_pos)++] & max_p);
    if (val < max_p) {
        *out_val = val;
        return UTILITY_SUCCESS;
    }
    for (;;) {
        unsigned char octet;
        if (*io_pos >= len || shift >= 28U) {
            return UTILITY_ERR_PROTOCOL;
        }
        octet = buf[(*io_pos)++];
        val += (size_t)(octet & 0x7FU) << shift;
        shift += 7U;
        if ((octet & 0x80U) == 0) {
            break;
        }
    }
    *out_val = val;
    return UTILITY_SUCCESS;
}

static utility_error_t qpack_dec_str(
    const unsigned char *buf,
    size_t len,
    size_t *io_pos,
    unsigned int huff_bit_mask,
    unsigned int len_prefix_bits,
    char *dst,
    size_t dst_cap
) {
    int is_huff;
    size_t slen = 0;
    utility_error_t rc;

    if (*io_pos >= len) return UTILITY_ERR_PROTOCOL;
    is_huff = (buf[*io_pos] & huff_bit_mask) ? 1 : 0;
    rc = qpack_dec_int(buf, len, io_pos, len_prefix_bits, &slen);
    if (rc != UTILITY_SUCCESS) return rc;
    if (slen > len - *io_pos) return UTILITY_ERR_PROTOCOL;

    if (is_huff) {
        rc = utility_hpack_huffman_decode(buf + *io_pos, slen, dst, dst_cap, NULL);
        *io_pos += slen;
        return rc;
    }
    if (slen + 1U > dst_cap) return UTILITY_ERROR_BUFFER_OVERFLOW;
    if (slen > 0) {
        memcpy(dst, buf + *io_pos, slen);
    }
    dst[slen] = '\0';
    *io_pos += slen;
    return UTILITY_SUCCESS;
}

utility_error_t utility_qpack_encode_headers(
    const utility_http_header_t *headers,
    size_t header_count,
    unsigned char *out_buf,
    size_t out_cap,
    size_t *out_len
) {
    size_t pos = 0;
    size_t i;
    utility_error_t rc;

    if (out_len) *out_len = 0;
    if ((!headers && header_count > 0) || !out_buf) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (out_cap < 2U) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    /* RFC 9204 §4.5.1 Encoded Field Section Prefix: RIC=0, Delta Base=0 */
    out_buf[pos++] = 0x00U;
    out_buf[pos++] = 0x00U;

    for (i = 0; i < header_count; i++) {
        size_t s;
        int exact_idx = -1;
        int name_idx = -1;
        const char *hn = headers[i].name;
        const char *hv = headers[i].value;
        size_t hnl;
        size_t hvl;

        if (!hn || !hv) {
            continue;
        }
        hnl = strlen(hn);
        hvl = strlen(hv);

        for (s = 0; s < 99U; s++) {
            if (utility_http_ascii_ieq(g_qpack_static[s].name, hn)) {
                if (name_idx < 0) {
                    name_idx = (int)s;
                }
                if (strcmp(g_qpack_static[s].value, hv) == 0) {
                    exact_idx = (int)s;
                    break;
                }
            }
        }

        if (exact_idx >= 0) {
            /* Indexed Field Line, static table (11xxxxxx, 6-bit prefix) */
            rc = qpack_enc_int(out_buf, out_cap, &pos, 0xC0U, 6U, (size_t)exact_idx);
            if (rc != UTILITY_SUCCESS) return rc;
        } else if (name_idx >= 0) {
            /* Literal Field Line With Static Name Reference (0101xxxx, 4-bit prefix) */
            rc = qpack_enc_int(out_buf, out_cap, &pos, 0x50U, 4U, (size_t)name_idx);
            if (rc != UTILITY_SUCCESS) return rc;
            rc = qpack_enc_int(out_buf, out_cap, &pos, 0x00U, 7U, hvl);
            if (rc != UTILITY_SUCCESS) return rc;
            if (hvl > out_cap - pos) return UTILITY_ERROR_BUFFER_OVERFLOW;
            if (hvl > 0) {
                memcpy(out_buf + pos, hv, hvl);
                pos += hvl;
            }
        } else {
            /* Literal Field Line With Literal Name (0010 0xxx, 3-bit name len) */
            size_t k;
            rc = qpack_enc_int(out_buf, out_cap, &pos, 0x20U, 3U, hnl);
            if (rc != UTILITY_SUCCESS) return rc;
            if (hnl > out_cap - pos) return UTILITY_ERROR_BUFFER_OVERFLOW;
            for (k = 0; k < hnl; k++) {
                unsigned char c = (unsigned char)hn[k];
                if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
                out_buf[pos++] = c;
            }
            rc = qpack_enc_int(out_buf, out_cap, &pos, 0x00U, 7U, hvl);
            if (rc != UTILITY_SUCCESS) return rc;
            if (hvl > out_cap - pos) return UTILITY_ERROR_BUFFER_OVERFLOW;
            if (hvl > 0) {
                memcpy(out_buf + pos, hv, hvl);
                pos += hvl;
            }
        }
    }

    if (out_len) *out_len = pos;
    return UTILITY_SUCCESS;
}

utility_error_t utility_qpack_decode_headers(
    const unsigned char *block,
    size_t block_len,
    utility_hpack_field_cb_fn cb,
    void *cb_ctx
) {
    size_t pos = 0;
    size_t ric = 0;
    size_t delta_base = 0;
    utility_error_t rc;

    if (!block || block_len < 2U) {
        return UTILITY_ERR_PROTOCOL;
    }

    /* Decode Encoded Field Section Prefix (RFC 9204 §4.5.1) */
    rc = qpack_dec_int(block, block_len, &pos, 8U, &ric);
    if (rc != UTILITY_SUCCESS) return rc;
    rc = qpack_dec_int(block, block_len, &pos, 7U, &delta_base);
    if (rc != UTILITY_SUCCESS) return rc;
    if (ric != 0) {
        /* Dynamic QPACK table disabled (SETTINGS_QPACK_MAX_TABLE_CAPACITY = 0) */
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }

    while (pos < block_len) {
        unsigned char b = block[pos];
        char name_buf[UTILITY_H2_HPACK_NAME_MAX];
        char val_buf[UTILITY_H2_HPACK_VAL_MAX];
        const char *sn = NULL;
        const char *sv = NULL;

        if (b & 0x80U) {
            /* Indexed Field Line: bit 6 (T=1 static, T=0 dynamic) */
            size_t idx = 0;
            if ((b & 0x40U) == 0) {
                return UTILITY_ERR_NOT_IMPLEMENTED;
            }
            rc = qpack_dec_int(block, block_len, &pos, 6U, &idx);
            if (rc != UTILITY_SUCCESS) return rc;
            rc = utility_qpack_static_lookup(idx, &sn, &sv);
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(sn, sv, cb_ctx) != 0) return UTILITY_ERROR;
        } else if ((b & 0xC0U) == 0x40U) {
            /* Literal Field Line With Name Reference: bit 4 (T=1 static) */
            size_t idx = 0;
            if ((b & 0x10U) == 0) {
                return UTILITY_ERR_NOT_IMPLEMENTED;
            }
            rc = qpack_dec_int(block, block_len, &pos, 4U, &idx);
            if (rc != UTILITY_SUCCESS) return rc;
            rc = utility_qpack_static_lookup(idx, &sn, NULL);
            if (rc != UTILITY_SUCCESS) return rc;
            rc = qpack_dec_str(block, block_len, &pos, 0x80U, 7U, val_buf, sizeof(val_buf));
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(sn, val_buf, cb_ctx) != 0) return UTILITY_ERROR;
        } else if ((b & 0xE0U) == 0x20U) {
            /* Literal Field Line With Literal Name: bit 3 (H), 3-bit name len */
            rc = qpack_dec_str(block, block_len, &pos, 0x08U, 3U, name_buf, sizeof(name_buf));
            if (rc != UTILITY_SUCCESS) return rc;
            rc = qpack_dec_str(block, block_len, &pos, 0x80U, 7U, val_buf, sizeof(val_buf));
            if (rc != UTILITY_SUCCESS) return rc;
            if (cb && cb(name_buf, val_buf, cb_ctx) != 0) return UTILITY_ERROR;
        } else {
            return UTILITY_ERR_PROTOCOL;
        }
    }

    return UTILITY_SUCCESS;
}

/* --- Non-Blocking POSIX UDP Helpers --- */

int utility_h3_udp_connect(const char *host, uint16_t port) {
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *rp;
    char port_str[16];
    int sock = -1;

    if (!host || port == 0) {
        return -1;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    sprintf(port_str, "%u", (unsigned int)port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return -1;
    }

    for (rp = res; rp != NULL; rp = rp->ai_next) {
        int fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        int flags;
        if (fd < 0) continue;
        flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
            close(fd);
            continue;
        }
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            sock = fd;
            break;
        }
        close(fd);
    }

    freeaddrinfo(res);
    return sock;
}

long utility_h3_udp_send(int fd, const void *buf, size_t len, int timeout_ms) {
    struct pollfd pfd;
    int prc;
    ssize_t n;

    if (fd < 0 || (!buf && len > 0)) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    do {
        prc = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 5000);
    } while (prc < 0 && errno == EINTR);
    if (prc <= 0 || (pfd.revents & (POLLERR | POLLNVAL))) {
        return (long)UTILITY_ERR_NET;
    }
    n = send(fd, buf, len, MSG_NOSIGNAL);
    return (n < 0) ? (long)UTILITY_ERR_NET : (long)n;
}

long utility_h3_udp_recv(int fd, void *buf, size_t cap, int timeout_ms) {
    struct pollfd pfd;
    int prc;
    ssize_t n;

    if (fd < 0 || !buf || cap == 0) {
        return (long)UTILITY_ERROR_NULL_POINTER;
    }
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    do {
        prc = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 5000);
    } while (prc < 0 && errno == EINTR);
    if (prc <= 0 || (pfd.revents & (POLLERR | POLLNVAL))) {
        return (long)UTILITY_ERR_NET;
    }
    n = recv(fd, buf, cap, 0);
    return (n < 0) ? (long)UTILITY_ERR_NET : (long)n;
}
