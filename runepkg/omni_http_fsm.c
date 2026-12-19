/*
 * omni_http_fsm.c - Tier 1 Pure C89 Transport-Agnostic HTTP/1.1 FSM
 * GPLv3 - Zero Socket Syscalls; Consumes Raw Byte Slices
 */

#include "omni_bridge.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>

typedef enum {
    FSM_STATE_STATUS_LINE = 0,
    FSM_STATE_HEADERS,
    FSM_STATE_BODY_FIXED,
    FSM_STATE_BODY_CHUNKED_SIZE,
    FSM_STATE_BODY_CHUNKED_DATA,
    FSM_STATE_BODY_CHUNKED_CRLF,
    FSM_STATE_DONE,
    FSM_STATE_ERROR
} fsm_state_t;

typedef struct {
    fsm_state_t state;
    int status_code;
    size_t content_length;
    size_t body_bytes_read;
    size_t chunk_remaining;
    int header_parsing_done;
    char line_buf[4096];
    size_t line_len;
} omni_http_fsm_t;

void omni_http_fsm_init(omni_http_fsm_t *fsm) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = FSM_STATE_STATUS_LINE;
}

int omni_http_fsm_is_done(const omni_http_fsm_t *fsm) {
    return (fsm && (fsm->state == FSM_STATE_DONE || fsm->state == FSM_STATE_ERROR));
}

int omni_http_fsm_status(const omni_http_fsm_t *fsm) {
    return fsm ? fsm->status_code : 0;
}

size_t omni_http_fsm_feed(
    omni_http_fsm_t *fsm,
    const uint8_t *data,
    size_t len,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data
) {
    size_t i = 0;
    size_t avail = 0;
    size_t needed = 0;
    size_t csize = 0;
    char *p = NULL;
    char *colon = NULL;
    char *val = NULL;

    if (!fsm || !data) return 0;

    while (i < len && fsm->state != FSM_STATE_DONE && fsm->state != FSM_STATE_ERROR) {
        uint8_t b = data[i];

        if (fsm->state == FSM_STATE_STATUS_LINE || fsm->state == FSM_STATE_HEADERS || fsm->state == FSM_STATE_BODY_CHUNKED_SIZE) {
            i++;
            if (b == '\n') {
                if (fsm->line_len > 0 && fsm->line_buf[fsm->line_len - 1] == '\r') {
                    fsm->line_buf[fsm->line_len - 1] = '\0';
                    fsm->line_len--;
                } else {
                    fsm->line_buf[fsm->line_len] = '\0';
                }

                if (fsm->state == FSM_STATE_STATUS_LINE) {
                    p = strchr(fsm->line_buf, ' ');
                    if (p) {
                        fsm->status_code = atoi(p + 1);
                    }
                    fsm->state = FSM_STATE_HEADERS;
                    fsm->line_len = 0;
                } else if (fsm->state == FSM_STATE_HEADERS) {
                    if (fsm->line_len == 0) {
                        fsm->header_parsing_done = 1;
                        if (fsm->chunk_remaining > 0) {
                            fsm->state = FSM_STATE_BODY_CHUNKED_SIZE;
                        } else {
                            fsm->state = FSM_STATE_BODY_FIXED;
                        }
                    } else {
                        colon = strchr(fsm->line_buf, ':');
                        if (colon) {
                            *colon = '\0';
                            val = colon + 1;
                            while (*val && isspace((unsigned char)*val)) val++;

                            if (header_cb) {
                                header_cb(fsm->line_buf, val, user_data);
                            }

                            if (strcasecmp(fsm->line_buf, "Content-Length") == 0) {
                                fsm->content_length = (size_t)strtoul(val, NULL, 10);
                            } else if (strcasecmp(fsm->line_buf, "Transfer-Encoding") == 0 && strstr(val, "chunked")) {
                                fsm->chunk_remaining = 1; /* flag chunked mode */
                            }
                        }
                    }
                    fsm->line_len = 0;
                } else if (fsm->state == FSM_STATE_BODY_CHUNKED_SIZE) {
                    csize = (size_t)strtoul(fsm->line_buf, NULL, 16);
                    fsm->line_len = 0;
                    if (csize == 0) {
                        fsm->state = FSM_STATE_DONE;
                    } else {
                        fsm->chunk_remaining = csize;
                        fsm->state = FSM_STATE_BODY_CHUNKED_DATA;
                    }
                }
            } else {
                if (fsm->line_len < sizeof(fsm->line_buf) - 1) {
                    fsm->line_buf[fsm->line_len++] = (char)b;
                }
            }
        } else if (fsm->state == FSM_STATE_BODY_FIXED) {
            avail = len - i;
            if (fsm->content_length > 0) {
                needed = fsm->content_length - fsm->body_bytes_read;
                if (avail > needed) avail = needed;
            }
            if (avail > 0) {
                if (data_sink_cb) {
                    data_sink_cb(data + i, avail, user_data);
                }
                fsm->body_bytes_read += avail;
                i += avail;
            }
            if (fsm->content_length > 0 && fsm->body_bytes_read >= fsm->content_length) {
                fsm->state = FSM_STATE_DONE;
            }
        } else if (fsm->state == FSM_STATE_BODY_CHUNKED_DATA) {
            avail = len - i;
            if (avail > fsm->chunk_remaining) avail = fsm->chunk_remaining;
            if (avail > 0) {
                if (data_sink_cb) {
                    data_sink_cb(data + i, avail, user_data);
                }
                fsm->chunk_remaining -= avail;
                fsm->body_bytes_read += avail;
                i += avail;
            }
            if (fsm->chunk_remaining == 0) {
                fsm->state = FSM_STATE_BODY_CHUNKED_CRLF;
            }
        } else if (fsm->state == FSM_STATE_BODY_CHUNKED_CRLF) {
            i++;
            if (b == '\n') {
                fsm->state = FSM_STATE_BODY_CHUNKED_SIZE;
            }
        }
    }
    return i;
}
