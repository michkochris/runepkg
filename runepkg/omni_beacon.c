/*
 * omni_beacon.c - Tier 1 WITH_CPP=0 POSIX Socket Floor & Rescue HTTP Client
 * GPLv3 - Pure C89 getaddrinfo(), socket(), connect(), poll()
 */

#include "omni_bridge.h"
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static const char* ELDER_FUTHARK[] = {
    "\xe1\x9a\xa0", "\xe1\x9a\xa2", "\xe1\x9a\xa6", "\xe1\x9a\xa8",
    "\xe1\x9a\xb1", "\xe1\x9a\xb2", "\xe1\x9a\xb7", "\xe1\x9a\xb9",
    "\xe1\x9a\xba", "\xe1\x9a\xbe", "\xe1\x9b\x81", "\xe1\x9b\x83",
    "\xe1\x9b\x87", "\xe1\x9b\x88", "\xe1\x9b\x89", "\xe1\x9b\x8a",
    "\xe1\x9b\x8f", "\xe1\x9b\x92", "\xe1\x9b\x96", "\xe1\x9b\x97",
    "\xe1\x9b\x9a", "\xe1\x9b\x9c", "\xe1\x9b\x9e", "\xe1\x9b\x9f"
};

void render_runic_progress(const char *label, size_t dl_now, size_t dl_total) {
    int width = 20;
    double fraction = (dl_total > 0) ? ((double)dl_now / (double)dl_total) : 0.0;
    int pos;
    int i;
    char disp_label[28];

    if (fraction > 1.0) fraction = 1.0;
    pos = (int)(width * fraction);

    if (label && label[0] != '\0') {
        snprintf(disp_label, sizeof(disp_label), "%s", label);
    } else {
        strcpy(disp_label, "fetching");
    }

    printf("\r\033[K  \033[1;34m->\033[0m %-25.25s [", disp_label);
    for (i = 0; i < width; i++) {
        if (i < pos) {
            printf("%s", ELDER_FUTHARK[i % 24]);
        } else {
            printf("·");
        }
    }
    printf("] \033[1;32m%5.1f%%\033[0m", fraction * 100.0);
    if (fraction >= 1.0) {
        printf("\n");
    }
    fflush(stdout);
}

static horizon_status_t omni_beacon_get_internal(
    const char *host,
    const char *port,
    const char *path,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data,
    int timeout_ms,
    int redirect_depth
);

static void parse_url_redirect(const char *location, char *out_host, size_t host_sz, char *out_port, size_t port_sz, char *out_path, size_t path_sz) {
    const char *p = location;
    const char *slash;
    size_t hlen;

    (void)port_sz;

    strcpy(out_port, "80");
    if (strncmp(p, "http://", 7) == 0) {
        p += 7;
    } else if (strncmp(p, "https://", 8) == 0) {
        p += 8;
        strcpy(out_port, "80");
    }

    slash = strchr(p, '/');
    if (slash) {
        hlen = (size_t)(slash - p);
        if (hlen >= host_sz) hlen = host_sz - 1;
        memcpy(out_host, p, hlen);
        out_host[hlen] = '\0';
        snprintf(out_path, path_sz, "%s", slash);
    } else {
        hlen = strlen(p);
        if (hlen >= host_sz) hlen = host_sz - 1;
        memcpy(out_host, p, hlen);
        out_host[hlen] = '\0';
        strcpy(out_path, "/");
    }
}

static horizon_status_t omni_beacon_get_internal(
    const char *host,
    const char *port,
    const char *path,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data,
    int timeout_ms,
    int redirect_depth
) {
    struct addrinfo hints, *res = NULL, *p = NULL;
    int sockfd = -1;
    horizon_status_t status = HZN_OK;
    char req_buf[2048];
    int req_len;
    struct pollfd pfd;
    uint8_t rx_buf[4096];
    int headers_complete = 0;
    int status_code = 0;
    char hdr_buf[8192];
    size_t hdr_len = 0;
    char redirect_location[2048];
    const char *body_start;
    size_t body_bytes;
    char *sep = NULL;
    char *status_ptr = NULL;
    char *loc_ptr = NULL;
    char *loc_end = NULL;
    char next_host[256];
    char next_port[16];
    char next_path[PATH_MAX];
    size_t l_len = 0;

    (void)header_cb;

    if (redirect_depth > 5) {
        return HZN_ERR_PROTOCOL;
    }

    redirect_location[0] = '\0';

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(host, port ? port : "80", &hints, &res) != 0) {
        return HZN_ERR_SOCKET;
    }

    for (p = res; p != NULL; p = p->ai_next) {
        sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sockfd < 0) continue;

        if (connect(sockfd, p->ai_addr, p->ai_addrlen) == 0) {
            break;
        }
        close(sockfd);
        sockfd = -1;
    }

    freeaddrinfo(res);
    if (sockfd < 0) {
        return HZN_ERR_SOCKET;
    }

    /* Format HTTP/1.1 request */
    req_len = snprintf(req_buf, sizeof(req_buf),
        "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: Omnivault-Beacon/1.0\r\n\r\n",
        path ? path : "/", host);

    if (write(sockfd, req_buf, req_len) < 0) {
        close(sockfd);
        return HZN_ERR_SOCKET;
    }

    pfd.fd = sockfd;
    pfd.events = POLLIN;

    while (1) {
        int ret = poll(&pfd, 1, timeout_ms);
        if (ret < 0) {
            status = HZN_ERR_SOCKET;
            break;
        }
        if (ret == 0) {
            status = HZN_ERR_TIMEOUT;
            break;
        }
        if (pfd.revents & POLLIN) {
            ssize_t n = read(sockfd, rx_buf, sizeof(rx_buf));
            if (n < 0) {
                status = HZN_ERR_SOCKET;
                break;
            }
            if (n == 0) {
                break; /* EOF */
            }

            if (!headers_complete) {
                size_t to_copy = (size_t)n;
                if (hdr_len + to_copy >= sizeof(hdr_buf) - 1) {
                    to_copy = sizeof(hdr_buf) - 1 - hdr_len;
                }
                memcpy(hdr_buf + hdr_len, rx_buf, to_copy);
                hdr_len += to_copy;
                hdr_buf[hdr_len] = '\0';

                sep = strstr(hdr_buf, "\r\n\r\n");
                if (!sep) {
                    sep = strstr(hdr_buf, "\n\n");
                }

                if (sep) {
                    headers_complete = 1;
                    status_ptr = strchr(hdr_buf, ' ');
                    if (status_ptr) {
                        status_code = atoi(status_ptr + 1);
                    }

                    /* Extract Location header if redirect */
                    loc_ptr = strcasestr(hdr_buf, "Location:");
                    if (!loc_ptr) loc_ptr = strcasestr(hdr_buf, "location:");
                    if (loc_ptr) {
                        loc_ptr += 9;
                        while (*loc_ptr && isspace((unsigned char)*loc_ptr)) loc_ptr++;
                        loc_end = strchr(loc_ptr, '\r');
                        if (!loc_end) loc_end = strchr(loc_ptr, '\n');
                        if (loc_end) {
                            l_len = (size_t)(loc_end - loc_ptr);
                            if (l_len >= sizeof(redirect_location)) l_len = sizeof(redirect_location) - 1;
                            strncpy(redirect_location, loc_ptr, l_len);
                            redirect_location[l_len] = '\0';
                        }
                    }

                    /* Determine offset to body */
                    body_start = sep + ((strstr(hdr_buf, "\r\n\r\n") == sep) ? 4 : 2);
                    body_bytes = (size_t)((hdr_buf + hdr_len) - body_start);

                    if (status_code >= 300 && status_code < 400 && redirect_location[0] != '\0') {
                        close(sockfd);
                        parse_url_redirect(redirect_location, next_host, sizeof(next_host), next_port, sizeof(next_port), next_path, sizeof(next_path));
                        return omni_beacon_get_internal(next_host, next_port, next_path, header_cb, data_sink_cb, user_data, timeout_ms, redirect_depth + 1);
                    }

                    if (body_bytes > 0 && data_sink_cb) {
                        data_sink_cb((const uint8_t *)body_start, body_bytes, user_data);
                    }
                }
            } else {
                if (data_sink_cb) {
                    data_sink_cb(rx_buf, (size_t)n, user_data);
                }
            }
        }
    }

    close(sockfd);
    return status;
}

horizon_status_t omni_beacon_get(
    const char *host,
    const char *port,
    const char *path,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data,
    int timeout_ms
) {
    horizon_status_t st = omni_beacon_get_internal(host, port, path, header_cb, data_sink_cb, user_data, timeout_ms, 0);
    if (st != HZN_OK) {
        usleep(200000);
        st = omni_beacon_get_internal(host, port, path, header_cb, data_sink_cb, user_data, timeout_ms, 0);
    }
    return st;
}
