/******************************************************************************
- Filename:    utility_http_fsm.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure ANSI C89 transport-agnostic HTTP/1.1 FSM engine.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_http_fsm.h"
#include <ctype.h>

enum {
    HTTP_EV_STATUS_OK     = 1,
    HTTP_EV_HDR_DONE_NONE = 2,
    HTTP_EV_HDR_DONE_CL   = 3,
    HTTP_EV_HDR_DONE_CHK  = 4,
    HTTP_EV_HDR_DONE_EOF  = 5,
    HTTP_EV_CHK_DATA      = 6,
    HTTP_EV_CHK_ZERO      = 7,
    HTTP_EV_CHK_CRLF      = 8,
    HTTP_EV_CHK_NEXT      = 9,
    HTTP_EV_COMPLETE      = 10
};

static const utility_sm_rule_t g_http_rules[] = {
    { UTILITY_HTTP_ST_STATUS_LINE,     HTTP_EV_STATUS_OK,     UTILITY_HTTP_ST_HEADERS,         NULL },
    { UTILITY_HTTP_ST_HEADERS,         HTTP_EV_HDR_DONE_NONE, UTILITY_HTTP_ST_DONE,            NULL },
    { UTILITY_HTTP_ST_HEADERS,         HTTP_EV_HDR_DONE_CL,   UTILITY_HTTP_ST_BODY_CL,         NULL },
    { UTILITY_HTTP_ST_HEADERS,         HTTP_EV_HDR_DONE_CHK,  UTILITY_HTTP_ST_BODY_CHUNK_SIZE, NULL },
    { UTILITY_HTTP_ST_HEADERS,         HTTP_EV_HDR_DONE_EOF,  UTILITY_HTTP_ST_BODY_UNTIL_EOF,  NULL },
    { UTILITY_HTTP_ST_BODY_CL,         HTTP_EV_COMPLETE,      UTILITY_HTTP_ST_DONE,            NULL },
    { UTILITY_HTTP_ST_BODY_CHUNK_SIZE, HTTP_EV_CHK_DATA,      UTILITY_HTTP_ST_BODY_CHUNK_DATA, NULL },
    { UTILITY_HTTP_ST_BODY_CHUNK_SIZE, HTTP_EV_CHK_ZERO,      UTILITY_HTTP_ST_BODY_TRAILERS,   NULL },
    { UTILITY_HTTP_ST_BODY_CHUNK_DATA, HTTP_EV_CHK_CRLF,      UTILITY_HTTP_ST_BODY_CHUNK_CRLF, NULL },
    { UTILITY_HTTP_ST_BODY_CHUNK_CRLF, HTTP_EV_CHK_NEXT,      UTILITY_HTTP_ST_BODY_CHUNK_SIZE, NULL },
    { UTILITY_HTTP_ST_BODY_TRAILERS,   HTTP_EV_COMPLETE,      UTILITY_HTTP_ST_DONE,            NULL },
    { UTILITY_HTTP_ST_BODY_UNTIL_EOF,  HTTP_EV_COMPLETE,      UTILITY_HTTP_ST_DONE,            NULL }
};

static int http_ascii_lower(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

int utility_http_ascii_ieq(const char *a, const char *b) {
    if (!a || !b) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (http_ascii_lower((unsigned char)*a) != http_ascii_lower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static int http_ascii_icontains_token(const char *haystack, const char *token) {
    size_t tlen;
    const char *p;

    if (!haystack || !token || token[0] == '\0') {
        return 0;
    }
    tlen = strlen(token);
    p = haystack;
    while (*p != '\0') {
        const char *start;
        size_t len;
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        start = p;
        while (*p != '\0' && *p != ',') {
            p++;
        }
        len = (size_t)(p - start);
        while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t')) {
            len--;
        }
        if (len == tlen) {
            size_t i;
            int eq = 1;
            for (i = 0; i < tlen; i++) {
                if (http_ascii_lower((unsigned char)start[i]) !=
                    http_ascii_lower((unsigned char)token[i])) {
                    eq = 0;
                    break;
                }
            }
            if (eq) {
                return 1;
            }
        }
    }
    return 0;
}

static int http_parse_u64_dec(const char *s, uint64_t *out) {
    uint64_t val = 0;
    size_t count = 0;

    if (!s || !out || s[0] == '\0') {
        return -1;
    }
    while (*s != '\0') {
        unsigned int d;
        if (*s < '0' || *s > '9') {
            return -1;
        }
        d = (unsigned int)(*s - '0');
        if (val > ((uint64_t)-1 - (uint64_t)d) / 10U) {
            return -1;
        }
        val = val * 10U + (uint64_t)d;
        s++;
        count++;
    }
    if (count == 0) {
        return -1;
    }
    *out = val;
    return 0;
}

static int http_parse_u64_hex_chunk(const char *line, uint64_t *out) {
    uint64_t val = 0;
    size_t digits = 0;
    const char *p = line;

    if (!line || !out) {
        return -1;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    while (*p != '\0' && *p != ';' && *p != ' ' && *p != '\t') {
        unsigned int d;
        if (*p >= '0' && *p <= '9') {
            d = (unsigned int)(*p - '0');
        } else if (*p >= 'a' && *p <= 'f') {
            d = (unsigned int)(*p - 'a' + 10);
        } else if (*p >= 'A' && *p <= 'F') {
            d = (unsigned int)(*p - 'A' + 10);
        } else {
            return -1;
        }
        if (val > ((uint64_t)-1 - (uint64_t)d) / 16U) {
            return -1;
        }
        val = (val << 4) | (uint64_t)d;
        p++;
        digits++;
    }
    if (digits == 0) {
        return -1;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p != '\0' && *p != ';') {
        return -1;
    }
    *out = val;
    return 0;
}

static void http_parse_content_range(utility_http_fsm_t *fsm, const char *val) {
    const char *p = val;
    const char *dash;
    const char *slash;
    char num[32];
    size_t nlen;
    uint64_t start_v = 0;
    uint64_t end_v = 0;
    uint64_t total_v = 0;

    if (!val) {
        return;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (strncmp(p, "bytes ", 6) != 0) {
        return;
    }
    p += 6;
    while (*p == ' ') {
        p++;
    }
    dash = strchr(p, '-');
    slash = strchr(p, '/');
    if (!dash || !slash || dash >= slash) {
        return;
    }
    nlen = (size_t)(dash - p);
    if (nlen == 0 || nlen >= sizeof(num)) return;
    memcpy(num, p, nlen);
    num[nlen] = '\0';
    if (http_parse_u64_dec(num, &start_v) != 0) return;

    nlen = (size_t)(slash - (dash + 1));
    if (nlen == 0 || nlen >= sizeof(num)) return;
    memcpy(num, dash + 1, nlen);
    num[nlen] = '\0';
    if (http_parse_u64_dec(num, &end_v) != 0) return;

    if (strcmp(slash + 1, "*") != 0) {
        if (http_parse_u64_dec(slash + 1, &total_v) != 0) return;
    }
    fsm->has_content_range = 1;
    fsm->range_start = start_v;
    fsm->range_end = end_v;
    fsm->range_total = total_v;
}

static utility_error_t http_fail(utility_http_fsm_t *fsm, utility_error_t err) {
    fsm->last_error = err;
    utility_sm_fail(&fsm->sm, UTILITY_HTTP_ST_ERROR, (int)err);
    return err;
}

static utility_error_t http_flush_body_sink(utility_http_fsm_t *fsm) {
    if (fsm->sink_flushed) {
        return UTILITY_SUCCESS;
    }
    fsm->sink_flushed = 1;
    if (fsm->body_sink) {
        utility_error_t rc = utility_sink_flush(fsm->body_sink, fsm->body_sink_ctx);
        if (rc != UTILITY_SUCCESS) {
            return http_fail(fsm, rc);
        }
    }
    return UTILITY_SUCCESS;
}

static utility_error_t http_handle_status_line(utility_http_fsm_t *fsm, const char *line) {
    int major;
    int minor;
    int code;

    /* Expected: HTTP/1.1 200 OK (reason phrase optional) */
    if (strncmp(line, "HTTP/", 5) != 0) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    if (line[5] < '0' || line[5] > '9' || line[6] != '.' ||
        line[7] < '0' || line[7] > '9' || line[8] != ' ') {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    major = line[5] - '0';
    minor = line[7] - '0';
    if (major != 1 || (minor != 0 && minor != 1)) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    if (line[9] < '0' || line[9] > '9' ||
        line[10] < '0' || line[10] > '9' ||
        line[11] < '0' || line[11] > '9') {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    if (line[12] != '\0' && line[12] != ' ') {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    code = (line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0');
    if (code < 100 || code > 599) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }

    fsm->http_major = major;
    fsm->http_minor = minor;
    fsm->status_code = code;
    fsm->keep_alive = (minor >= 1) ? 1 : 0;

    if (utility_sm_step(&fsm->sm, HTTP_EV_STATUS_OK) != UTILITY_SUCCESS) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    return UTILITY_SUCCESS;
}

static utility_error_t http_handle_header_line(utility_http_fsm_t *fsm, char *line) {
    char *colon;
    char *name;
    char *val;
    char *end;

    /* Blank line ends headers */
    if (line[0] == '\0') {
        /* Reject smuggling combination: both Transfer-Encoding and Content-Length */
        if (fsm->is_chunked && fsm->has_content_length) {
            return http_fail(fsm, UTILITY_ERR_PROTOCOL);
        }

        /* Bodyless responses: HEAD, 1xx, 204, 304 */
        if (fsm->is_head_request ||
            (fsm->status_code >= 100 && fsm->status_code < 200) ||
            fsm->status_code == 204 ||
            fsm->status_code == 304) {
            utility_sm_step(&fsm->sm, HTTP_EV_HDR_DONE_NONE);
            return http_flush_body_sink(fsm);
        }

        if (fsm->is_chunked) {
            utility_sm_step(&fsm->sm, HTTP_EV_HDR_DONE_CHK);
            return UTILITY_SUCCESS;
        }

        if (fsm->has_content_length) {
            if (fsm->content_length == 0) {
                utility_sm_step(&fsm->sm, HTTP_EV_HDR_DONE_NONE);
                return http_flush_body_sink(fsm);
            }
            utility_sm_step(&fsm->sm, HTTP_EV_HDR_DONE_CL);
            return UTILITY_SUCCESS;
        }

        /* Neither CL nor chunked -> read until connection EOF */
        fsm->keep_alive = 0;
        utility_sm_step(&fsm->sm, HTTP_EV_HDR_DONE_EOF);
        return UTILITY_SUCCESS;
    }

    fsm->header_count++;
    if (fsm->header_count > 256) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }

    colon = strchr(line, ':');
    if (!colon || colon == line) {
        return http_fail(fsm, UTILITY_ERR_PROTOCOL);
    }
    *colon = '\0';
    name = line;
    /* RFC 9112 forbids whitespace before ':' in field-name */
    {
        const char *chk = name;
        while (*chk != '\0') {
            if (*chk == ' ' || *chk == '\t') {
                return http_fail(fsm, UTILITY_ERR_PROTOCOL);
            }
            chk++;
        }
    }

    val = colon + 1;
    while (*val == ' ' || *val == '\t') {
        val++;
    }
    end = val + strlen(val);
    while (end > val && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    *end = '\0';

    if (utility_http_ascii_ieq(name, "Content-Length")) {
        uint64_t parsed = 0;
        if (http_parse_u64_dec(val, &parsed) != 0) {
            return http_fail(fsm, UTILITY_ERR_PROTOCOL);
        }
        if (fsm->has_content_length && fsm->content_length != parsed) {
            return http_fail(fsm, UTILITY_ERR_PROTOCOL);
        }
        fsm->has_content_length = 1;
        fsm->content_length = parsed;
    } else if (utility_http_ascii_ieq(name, "Transfer-Encoding")) {
        if (http_ascii_icontains_token(val, "chunked")) {
            fsm->is_chunked = 1;
        }
    } else if (utility_http_ascii_ieq(name, "Connection")) {
        if (http_ascii_icontains_token(val, "close")) {
            fsm->keep_alive = 0;
        } else if (http_ascii_icontains_token(val, "keep-alive")) {
            fsm->keep_alive = 1;
        }
    } else if (utility_http_ascii_ieq(name, "Location")) {
        size_t l = strlen(val);
        if (l >= sizeof(fsm->location)) {
            return http_fail(fsm, UTILITY_ERROR_BUFFER_OVERFLOW);
        }
        memcpy(fsm->location, val, l + 1);
    } else if (utility_http_ascii_ieq(name, "Content-Range")) {
        http_parse_content_range(fsm, val);
    } else if (utility_http_ascii_ieq(name, "Alt-Svc")) {
        size_t l = strlen(val);
        if (l < sizeof(fsm->alt_svc)) {
            memcpy(fsm->alt_svc, val, l + 1);
            fsm->has_alt_svc = 1;
        }
    }

    if (fsm->header_cb) {
        if (fsm->header_cb(name, val, fsm->header_cb_ctx) != 0) {
            return http_fail(fsm, UTILITY_ERROR);
        }
    }
    return UTILITY_SUCCESS;
}

static utility_error_t http_emit_body(utility_http_fsm_t *fsm, const unsigned char *p, size_t n) {
    if (n == 0) {
        return UTILITY_SUCCESS;
    }
    fsm->body_bytes_received += (uint64_t)n;
    if (fsm->body_sink) {
        long rc = fsm->body_sink(p, n, fsm->body_sink_ctx);
        if (rc < 0) {
            return http_fail(fsm, (utility_error_t)rc);
        }
    }
    return UTILITY_SUCCESS;
}

void utility_http_fsm_init(
    utility_http_fsm_t *fsm,
    int is_head_request,
    utility_sink_fn body_sink,
    void *body_sink_ctx,
    utility_http_header_cb_fn header_cb,
    void *header_cb_ctx
) {
    if (!fsm) {
        return;
    }
    memset(fsm, 0, sizeof(*fsm));
    utility_sm_init(
        &fsm->sm,
        UTILITY_HTTP_ST_STATUS_LINE,
        g_http_rules,
        sizeof(g_http_rules) / sizeof(g_http_rules[0]),
        NULL,
        fsm
    );
    fsm->is_head_request = is_head_request ? 1 : 0;
    fsm->body_sink = body_sink;
    fsm->body_sink_ctx = body_sink_ctx;
    fsm->header_cb = header_cb;
    fsm->header_cb_ctx = header_cb_ctx;
    fsm->last_error = UTILITY_SUCCESS;
}

/* Accumulate a single CRLF/LF line into fsm->line_buf; returns 1 when complete. */
static int http_read_line_byte(utility_http_fsm_t *fsm, unsigned char c, utility_error_t *out_err) {
    if (c == '\n') {
        if (fsm->line_len > 0 && fsm->line_buf[fsm->line_len - 1] == '\r') {
            fsm->line_len--;
        }
        fsm->line_buf[fsm->line_len] = '\0';
        return 1;
    }
    if (fsm->line_len + 1 >= sizeof(fsm->line_buf)) {
        *out_err = http_fail(fsm, UTILITY_ERR_PROTOCOL);
        return -1;
    }
    fsm->line_buf[fsm->line_len++] = (char)c;
    return 0;
}

utility_error_t utility_http_fsm_feed(
    utility_http_fsm_t *fsm,
    const void *data,
    size_t len,
    size_t *out_consumed
) {
    const unsigned char *p = (const unsigned char *)data;
    size_t i = 0;

    if (out_consumed) {
        *out_consumed = 0;
    }
    if (!fsm || (!data && len > 0)) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    while (i < len) {
        int st = utility_sm_state(&fsm->sm);
        utility_error_t err = UTILITY_SUCCESS;

        if (st == UTILITY_HTTP_ST_DONE) {
            break;
        }
        if (st == UTILITY_HTTP_ST_ERROR) {
            return fsm->last_error != UTILITY_SUCCESS ? fsm->last_error : UTILITY_ERR_PROTOCOL;
        }

        if (st == UTILITY_HTTP_ST_STATUS_LINE ||
            st == UTILITY_HTTP_ST_HEADERS ||
            st == UTILITY_HTTP_ST_BODY_CHUNK_SIZE ||
            st == UTILITY_HTTP_ST_BODY_TRAILERS) {
            int got = http_read_line_byte(fsm, p[i++], &err);
            if (got < 0) {
                if (out_consumed) *out_consumed = i;
                return err;
            }
            if (got == 0) {
                continue;
            }

            if (st == UTILITY_HTTP_ST_STATUS_LINE) {
                err = http_handle_status_line(fsm, fsm->line_buf);
            } else if (st == UTILITY_HTTP_ST_HEADERS) {
                err = http_handle_header_line(fsm, fsm->line_buf);
            } else if (st == UTILITY_HTTP_ST_BODY_CHUNK_SIZE) {
                uint64_t csz = 0;
                if (http_parse_u64_hex_chunk(fsm->line_buf, &csz) != 0) {
                    err = http_fail(fsm, UTILITY_ERR_PROTOCOL);
                } else if (csz == 0) {
                    utility_sm_step(&fsm->sm, HTTP_EV_CHK_ZERO);
                } else {
                    fsm->chunk_remaining = csz;
                    utility_sm_step(&fsm->sm, HTTP_EV_CHK_DATA);
                }
            } else if (st == UTILITY_HTTP_ST_BODY_TRAILERS) {
                if (fsm->line_buf[0] == '\0') {
                    utility_sm_step(&fsm->sm, HTTP_EV_COMPLETE);
                    err = http_flush_body_sink(fsm);
                }
                /* Non-empty trailer lines are cleanly drained until empty line */
            }
            fsm->line_len = 0;
            if (err != UTILITY_SUCCESS) {
                if (out_consumed) *out_consumed = i;
                return err;
            }
        } else if (st == UTILITY_HTTP_ST_BODY_CL) {
            uint64_t rem = fsm->content_length - fsm->body_bytes_received;
            size_t avail = len - i;
            size_t take = ((uint64_t)avail < rem) ? avail : (size_t)rem;

            err = http_emit_body(fsm, p + i, take);
            i += take;
            if (err != UTILITY_SUCCESS) {
                if (out_consumed) *out_consumed = i;
                return err;
            }
            if (fsm->body_bytes_received >= fsm->content_length) {
                utility_sm_step(&fsm->sm, HTTP_EV_COMPLETE);
                err = http_flush_body_sink(fsm);
                if (err != UTILITY_SUCCESS) {
                    if (out_consumed) *out_consumed = i;
                    return err;
                }
            }
        } else if (st == UTILITY_HTTP_ST_BODY_CHUNK_DATA) {
            size_t avail = len - i;
            size_t take = ((uint64_t)avail < fsm->chunk_remaining) ? avail : (size_t)fsm->chunk_remaining;

            err = http_emit_body(fsm, p + i, take);
            i += take;
            fsm->chunk_remaining -= (uint64_t)take;
            if (err != UTILITY_SUCCESS) {
                if (out_consumed) *out_consumed = i;
                return err;
            }
            if (fsm->chunk_remaining == 0) {
                fsm->chunk_crlf_pos = 0;
                utility_sm_step(&fsm->sm, HTTP_EV_CHK_CRLF);
            }
        } else if (st == UTILITY_HTTP_ST_BODY_CHUNK_CRLF) {
            unsigned char c = p[i++];
            if (fsm->chunk_crlf_pos == 0) {
                if (c == '\r') {
                    fsm->chunk_crlf_pos = 1;
                } else if (c == '\n') {
                    utility_sm_step(&fsm->sm, HTTP_EV_CHK_NEXT);
                } else {
                    if (out_consumed) *out_consumed = i;
                    return http_fail(fsm, UTILITY_ERR_PROTOCOL);
                }
            } else {
                if (c == '\n') {
                    utility_sm_step(&fsm->sm, HTTP_EV_CHK_NEXT);
                } else {
                    if (out_consumed) *out_consumed = i;
                    return http_fail(fsm, UTILITY_ERR_PROTOCOL);
                }
            }
        } else if (st == UTILITY_HTTP_ST_BODY_UNTIL_EOF) {
            size_t take = len - i;
            err = http_emit_body(fsm, p + i, take);
            i += take;
            if (err != UTILITY_SUCCESS) {
                if (out_consumed) *out_consumed = i;
                return err;
            }
        }
    }

    if (out_consumed) {
        *out_consumed = i;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_http_fsm_eof(utility_http_fsm_t *fsm) {
    int st;

    if (!fsm) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    st = utility_sm_state(&fsm->sm);
    if (st == UTILITY_HTTP_ST_DONE) {
        return http_flush_body_sink(fsm);
    }
    if (st == UTILITY_HTTP_ST_BODY_UNTIL_EOF) {
        utility_sm_step(&fsm->sm, HTTP_EV_COMPLETE);
        return http_flush_body_sink(fsm);
    }
    return http_fail(fsm, UTILITY_ERR_TRUNCATED);
}

int utility_http_fsm_is_done(const utility_http_fsm_t *fsm) {
    return (fsm && utility_sm_state(&fsm->sm) == UTILITY_HTTP_ST_DONE) ? 1 : 0;
}

int utility_http_fsm_is_error(const utility_http_fsm_t *fsm) {
    return (fsm && utility_sm_state(&fsm->sm) == UTILITY_HTTP_ST_ERROR) ? 1 : 0;
}

int utility_http_fsm_is_redirect(const utility_http_fsm_t *fsm) {
    if (!fsm) {
        return 0;
    }
    if (fsm->location[0] == '\0') {
        return 0;
    }
    return (fsm->status_code == 301 || fsm->status_code == 302 ||
            fsm->status_code == 303 || fsm->status_code == 307 ||
            fsm->status_code == 308) ? 1 : 0;
}

static int http_has_crlf(const char *s) {
    if (!s) {
        return 0;
    }
    while (*s != '\0') {
        if (*s == '\r' || *s == '\n') {
            return 1;
        }
        s++;
    }
    return 0;
}

utility_error_t utility_http_parse_url(const char *url, utility_http_url_t *out) {
    const char *p;
    const char *host_start;
    const char *host_end;
    const char *path_start;
    size_t hlen;
    size_t plen;

    if (!url || !out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (http_has_crlf(url)) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    memset(out, 0, sizeof(*out));

    if (strncmp(url, "http://", 7) == 0) {
        strcpy(out->scheme, "http");
        out->port = 80;
        out->is_https = 0;
        p = url + 7;
    } else if (strncmp(url, "https://", 8) == 0) {
        strcpy(out->scheme, "https");
        out->port = 443;
        out->is_https = 1;
        p = url + 8;
    } else {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    host_start = p;
    while (*p != '\0' && *p != '/' && *p != ':' && *p != '?') {
        p++;
    }
    host_end = p;
    hlen = (size_t)(host_end - host_start);
    if (hlen == 0 || hlen >= sizeof(out->host)) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    memcpy(out->host, host_start, hlen);
    out->host[hlen] = '\0';

    if (*p == ':') {
        unsigned long port_v = 0;
        const char *port_p = p + 1;
        if (*port_p < '0' || *port_p > '9') {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        while (*port_p >= '0' && *port_p <= '9') {
            port_v = port_v * 10UL + (unsigned long)(*port_p - '0');
            if (port_v > 65535UL) {
                return UTILITY_ERROR_INVALID_INPUT;
            }
            port_p++;
        }
        if (port_v == 0 || (*port_p != '\0' && *port_p != '/' && *port_p != '?')) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        out->port = (uint16_t)port_v;
        p = port_p;
    }

    if (*p == '\0') {
        strcpy(out->path, "/");
    } else if (*p == '?') {
        plen = strlen(p);
        if (plen + 2 >= sizeof(out->path)) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        out->path[0] = '/';
        memcpy(out->path + 1, p, plen + 1);
    } else {
        path_start = p;
        plen = strlen(path_start);
        if (plen >= sizeof(out->path)) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        memcpy(out->path, path_start, plen + 1);
    }

    return UTILITY_SUCCESS;
}

utility_error_t utility_http_resolve_redirect(
    const utility_http_url_t *base,
    const char *location,
    utility_http_url_t *out_next,
    int *out_cross_origin
) {
    utility_error_t rc;
    int cross = 0;

    if (out_cross_origin) {
        *out_cross_origin = 0;
    }
    if (!base || !location || !out_next || location[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (http_has_crlf(location)) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    if (strncmp(location, "http://", 7) == 0 || strncmp(location, "https://", 8) == 0) {
        rc = utility_http_parse_url(location, out_next);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    } else if (strncmp(location, "//", 2) == 0) {
        char combined[UTILITY_HTTP_LOCATION_MAX + 16];
        size_t slen = strlen(base->scheme);
        size_t llen = strlen(location);
        if (slen + 1 + llen >= sizeof(combined)) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        memcpy(combined, base->scheme, slen);
        combined[slen] = ':';
        memcpy(combined + slen + 1, location, llen + 1);
        rc = utility_http_parse_url(combined, out_next);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    } else {
        *out_next = *base;
        if (location[0] == '/') {
            size_t l = strlen(location);
            if (l >= sizeof(out_next->path)) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
            memcpy(out_next->path, location, l + 1);
        } else {
            const char *last_slash = strrchr(base->path, '/');
            size_t prefix_len = last_slash ? (size_t)(last_slash - base->path + 1) : 1;
            size_t l = strlen(location);
            if (prefix_len + l >= sizeof(out_next->path)) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
            if (last_slash) {
                memcpy(out_next->path, base->path, prefix_len);
            } else {
                out_next->path[0] = '/';
            }
            memcpy(out_next->path + prefix_len, location, l + 1);
        }
    }

    if (!utility_http_ascii_ieq(base->scheme, out_next->scheme) ||
        !utility_http_ascii_ieq(base->host, out_next->host) ||
        base->port != out_next->port) {
        cross = 1;
    }
    if (out_cross_origin) {
        *out_cross_origin = cross;
    }
    return UTILITY_SUCCESS;
}

int utility_http_is_sensitive_header(const char *header_name) {
    if (!header_name) {
        return 0;
    }
    if (utility_http_ascii_ieq(header_name, "Authorization") ||
        utility_http_ascii_ieq(header_name, "Proxy-Authorization") ||
        utility_http_ascii_ieq(header_name, "Cookie")) {
        return 1;
    }
    return 0;
}

static int http_append_str(char *buf, size_t cap, size_t *pos, const char *s) {
    size_t n = strlen(s);
    if (n > cap - *pos - 1) {
        return -1;
    }
    memcpy(buf + *pos, s, n);
    *pos += n;
    buf[*pos] = '\0';
    return 0;
}

static int http_append_u64(char *buf, size_t cap, size_t *pos, uint64_t v) {
    char tmp[32];
    size_t k = 0;
    if (v == 0) {
        tmp[k++] = '0';
    } else {
        while (v > 0 && k < sizeof(tmp)) {
            tmp[k++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
    }
    if (k > cap - *pos - 1) {
        return -1;
    }
    while (k > 0) {
        buf[(*pos)++] = tmp[--k];
    }
    buf[*pos] = '\0';
    return 0;
}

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
) {
    size_t pos = 0;
    size_t i;
    int has_ua = 0;
    int default_port;

    if (!out_buf || out_cap < 32 || !method || !url) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (http_has_crlf(method) || http_has_crlf(url->host) || http_has_crlf(url->path)) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    out_buf[0] = '\0';

    if (http_append_str(out_buf, out_cap, &pos, method) != 0 ||
        http_append_str(out_buf, out_cap, &pos, " ") != 0 ||
        http_append_str(out_buf, out_cap, &pos, url->path) != 0 ||
        http_append_str(out_buf, out_cap, &pos, " HTTP/1.1\r\nHost: ") != 0 ||
        http_append_str(out_buf, out_cap, &pos, url->host) != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    default_port = url->is_https ? 443 : 80;
    if ((int)url->port != default_port) {
        if (http_append_str(out_buf, out_cap, &pos, ":") != 0 ||
            http_append_u64(out_buf, out_cap, &pos, (uint64_t)url->port) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }
    if (http_append_str(out_buf, out_cap, &pos, "\r\n") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (range_start > 0) {
        if (http_append_str(out_buf, out_cap, &pos, "Range: bytes=") != 0 ||
            http_append_u64(out_buf, out_cap, &pos, range_start) != 0 ||
            http_append_str(out_buf, out_cap, &pos, "-\r\n") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    if (http_append_str(out_buf, out_cap, &pos,
            keep_alive ? "Connection: keep-alive\r\n" : "Connection: close\r\n") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    for (i = 0; i < extra_header_count; i++) {
        if (!extra_headers || !extra_headers[i].name || !extra_headers[i].value) {
            continue;
        }
        if (http_has_crlf(extra_headers[i].name) || http_has_crlf(extra_headers[i].value)) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        if (utility_http_ascii_ieq(extra_headers[i].name, "User-Agent")) {
            has_ua = 1;
        }
        if (http_append_str(out_buf, out_cap, &pos, extra_headers[i].name) != 0 ||
            http_append_str(out_buf, out_cap, &pos, ": ") != 0 ||
            http_append_str(out_buf, out_cap, &pos, extra_headers[i].value) != 0 ||
            http_append_str(out_buf, out_cap, &pos, "\r\n") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    if (!has_ua) {
        if (http_append_str(out_buf, out_cap, &pos, "User-Agent: arch-utils/0.1\r\n") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    if (http_append_str(out_buf, out_cap, &pos, "\r\n") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (out_len) {
        *out_len = pos;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_http_parse_altsvc(
    const char *header_val,
    uint16_t default_port,
    utility_http_altsvc_t *out,
    size_t max_out,
    size_t *out_count
) {
    const char *p;
    size_t count = 0;

    if (out_count) {
        *out_count = 0;
    }
    if (!header_val || !out || max_out == 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    p = header_val;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (utility_http_ascii_ieq(p, "clear")) {
        memset(&out[0], 0, sizeof(out[0]));
        out[0].is_clear = 1;
        if (out_count) {
            *out_count = 1;
        }
        return UTILITY_SUCCESS;
    }

    while (*p != '\0' && count < max_out) {
        utility_http_altsvc_t entry;
        const char *proto_s;
        size_t proto_len;
        const char *auth_s;
        const char *auth_e;
        const char *colon;

        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        memset(&entry, 0, sizeof(entry));
        entry.max_age_sec = 86400U; /* RFC 7838 §3.1 default 24h */
        entry.port = default_port;

        proto_s = p;
        while (*p != '\0' && *p != '=' && *p != ',' && *p != ';') {
            p++;
        }
        proto_len = (size_t)(p - proto_s);
        if (*p != '=' || proto_len == 0 || proto_len >= sizeof(entry.proto_id)) {
            while (*p != '\0' && *p != ',') {
                p++;
            }
            continue;
        }
        memcpy(entry.proto_id, proto_s, proto_len);
        entry.proto_id[proto_len] = '\0';
        p++; /* skip '=' */

        if (*p != '"') {
            while (*p != '\0' && *p != ',') {
                p++;
            }
            continue;
        }
        p++; /* skip opening '"' */
        auth_s = p;
        while (*p != '\0' && *p != '"') {
            p++;
        }
        if (*p != '"') {
            break;
        }
        auth_e = p;
        p++; /* skip closing '"' */

        /* Parse "[host]:port" inside quotes */
        colon = NULL;
        {
            const char *scan = auth_e;
            while (scan > auth_s) {
                scan--;
                if (*scan == ':') {
                    colon = scan;
                    break;
                }
            }
        }
        if (colon && colon + 1 < auth_e) {
            size_t hlen = (size_t)(colon - auth_s);
            unsigned long port_v = 0;
            const char *pp = colon + 1;
            int valid_port = 1;

            if (hlen > 0 && hlen < sizeof(entry.host)) {
                memcpy(entry.host, auth_s, hlen);
                entry.host[hlen] = '\0';
            }
            while (pp < auth_e) {
                if (*pp < '0' || *pp > '9') {
                    valid_port = 0;
                    break;
                }
                port_v = port_v * 10UL + (unsigned long)(*pp - '0');
                if (port_v > 65535UL) {
                    valid_port = 0;
                    break;
                }
                pp++;
            }
            if (valid_port && port_v > 0 && port_v <= 65535UL) {
                entry.port = (uint16_t)port_v;
            }
        }

        /* Parse optional semicolon parameters (e.g. ; ma=2592000) */
        while (*p != '\0' && *p != ',') {
            if (*p == ';') {
                const char *pk;
                size_t pk_len;
                p++;
                while (*p == ' ' || *p == '\t') {
                    p++;
                }
                pk = p;
                while (*p != '\0' && *p != '=' && *p != ';' && *p != ',') {
                    p++;
                }
                pk_len = (size_t)(p - pk);
                if (*p == '=') {
                    p++;
                    if (pk_len == 2 &&
                        http_ascii_lower((unsigned char)pk[0]) == 'm' &&
                        http_ascii_lower((unsigned char)pk[1]) == 'a') {
                        unsigned long ma = 0;
                        while (*p >= '0' && *p <= '9') {
                            if (ma < 429496729UL) {
                                ma = ma * 10UL + (unsigned long)(*p - '0');
                            }
                            p++;
                        }
                        entry.max_age_sec = (uint32_t)ma;
                    }
                    while (*p != '\0' && *p != ';' && *p != ',') {
                        p++;
                    }
                }
            } else {
                p++;
            }
        }

        out[count++] = entry;
    }

    if (out_count) {
        *out_count = count;
    }
    return UTILITY_SUCCESS;
}
