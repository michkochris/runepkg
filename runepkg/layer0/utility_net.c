/******************************************************************************
- Filename:    utility_net.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Layer 0 pure ANSI C89 multithreaded POSIX socket floor with
               per-session HTTP/1.1 keep-alive connection pooling (MSG_NOSIGNAL
               + stale-socket auto-retry), RFC 7838 Alt-Svc discovery cache,
               clean-room HTTP/2 (h2c / ALPN h2) multiplexing, HTTP/3 codec
               wiring, pluggable TLS 1.3 vtable, and Tier 3 driver seam.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_net.h"
#include "utility_h2.h"
#include "utility_h3.h"

#include <sys/socket.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define NET_POOL_MAX_SLOTS     16
#define NET_POOL_IDLE_TTL_SEC  60
#define NET_ALTSVC_MAX_ENTRIES 32

typedef struct {
    int              used;
    char             host[UTILITY_HTTP_HOST_MAX];
    uint16_t         port;
    int              is_https;
    utility_net_io_t io;
    time_t           last_used;
} net_pool_slot_t;

typedef struct {
    int             used;
    char            host[UTILITY_HTTP_HOST_MAX];
    uint16_t        port;
    utility_proto_t proto;
    uint16_t        alt_port;
    time_t          expires_at;
} net_altsvc_slot_t;

struct utility_net_session {
    utility_tri_cfg_t           cfg;
    utility_proto_t             preferred_proto;
    pthread_mutex_t             mu;
    const utility_tls_driver_t *tls_driver;
    net_pool_slot_t             pool[NET_POOL_MAX_SLOTS];
    net_altsvc_slot_t           altsvc[NET_ALTSVC_MAX_ENTRIES];
    utility_net_pool_stats_t    stats;
};

static pthread_mutex_t g_driver_mu = PTHREAD_MUTEX_INITIALIZER;
static const utility_net_driver_t *g_custom_driver = NULL;
static const utility_tls_driver_t *g_tls_driver = NULL;

/* Forward declarations for built-in POSIX driver */
static utility_error_t posix_driver_execute(
    utility_net_session_t *session,
    const utility_net_req_t *req,
    utility_net_resp_t *resp
);
static utility_error_t posix_driver_execute_batch(
    utility_net_session_t *session,
    const utility_net_req_t *reqs,
    utility_net_resp_t *resps,
    size_t count
);

static const utility_net_driver_t g_posix_driver = {
    "arch-utils-posix-h1-h2-h3-core",
    0, /* supports_tls (enabled via pluggable utility_tls_driver_t) */
    1, /* supports_http2 (clean-room RFC 9113 / HPACK) */
    0, /* supports_http3 (requires QUIC TLS 1.3 provider) */
    posix_driver_execute,
    posix_driver_execute_batch
};

/* --- Unified Transport Close Helper --- */

static void net_io_reset(utility_net_io_t *io) {
    if (!io) {
        return;
    }
    io->fd = -1;
    io->tls = NULL;
    io->tls_ctx = NULL;
}

static void net_io_close(utility_net_io_t *io) {
    if (!io) {
        return;
    }
    if (io->tls && io->tls->close && io->tls_ctx) {
        io->tls->close(io->tls_ctx);
    }
    if (io->fd >= 0) {
        close(io->fd);
    }
    net_io_reset(io);
}

/* --- Session Lifecycle & Configuration --- */

utility_net_session_t *utility_net_session_create(
    const utility_tri_cfg_t *cfg,
    utility_proto_t preferred_proto
) {
    utility_net_session_t *s;
    size_t i;

    s = (utility_net_session_t *)calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    if (cfg) {
        s->cfg = *cfg;
    } else {
        utility_tri_cfg_init(&s->cfg);
    }
    if (s->cfg.max_threads < UTILITY_CFG_MIN_THREADS) {
        s->cfg.max_threads = UTILITY_CFG_MIN_THREADS;
    }
    if (s->cfg.max_threads > UTILITY_CFG_MAX_THREADS) {
        s->cfg.max_threads = UTILITY_CFG_MAX_THREADS;
    }
    s->preferred_proto = preferred_proto;
    pthread_mutex_init(&s->mu, NULL);
    for (i = 0; i < NET_POOL_MAX_SLOTS; i++) {
        net_io_reset(&s->pool[i].io);
    }
    return s;
}

void utility_net_session_destroy(utility_net_session_t *session) {
    size_t i;
    if (!session) {
        return;
    }
    pthread_mutex_lock(&session->mu);
    for (i = 0; i < NET_POOL_MAX_SLOTS; i++) {
        if (session->pool[i].used) {
            net_io_close(&session->pool[i].io);
            session->pool[i].used = 0;
        }
    }
    pthread_mutex_unlock(&session->mu);
    pthread_mutex_destroy(&session->mu);
    free(session);
}

const utility_tri_cfg_t *utility_net_session_config(const utility_net_session_t *session) {
    return session ? &session->cfg : NULL;
}

utility_proto_t utility_net_session_proto(const utility_net_session_t *session) {
    return session ? session->preferred_proto : UTILITY_PROTO_AUTO;
}

void utility_net_session_set_tls_driver(
    utility_net_session_t *session,
    const utility_tls_driver_t *tls_driver
) {
    if (!session) {
        return;
    }
    pthread_mutex_lock(&session->mu);
    session->tls_driver = tls_driver;
    pthread_mutex_unlock(&session->mu);
}

void utility_net_session_get_stats(
    const utility_net_session_t *session,
    utility_net_pool_stats_t *out_stats
) {
    utility_net_session_t *mut_s;
    if (!out_stats) {
        return;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    if (!session) {
        return;
    }
    mut_s = (utility_net_session_t *)session;
    pthread_mutex_lock(&mut_s->mu);
    *out_stats = mut_s->stats;
    pthread_mutex_unlock(&mut_s->mu);
}

void utility_net_register_driver(const utility_net_driver_t *driver) {
    pthread_mutex_lock(&g_driver_mu);
    g_custom_driver = driver;
    pthread_mutex_unlock(&g_driver_mu);
}

const utility_net_driver_t *utility_net_active_driver(void) {
    const utility_net_driver_t *drv;
    pthread_mutex_lock(&g_driver_mu);
    drv = g_custom_driver ? g_custom_driver : &g_posix_driver;
    pthread_mutex_unlock(&g_driver_mu);
    return drv;
}

void utility_net_register_tls_driver(const utility_tls_driver_t *tls_driver) {
    pthread_mutex_lock(&g_driver_mu);
    g_tls_driver = tls_driver;
    pthread_mutex_unlock(&g_driver_mu);
}

const utility_tls_driver_t *utility_net_active_tls_driver(void) {
    const utility_tls_driver_t *drv;
    pthread_mutex_lock(&g_driver_mu);
    drv = g_tls_driver;
    pthread_mutex_unlock(&g_driver_mu);
    return drv;
}

static const utility_tls_driver_t *net_session_effective_tls(utility_net_session_t *session) {
    const utility_tls_driver_t *drv = NULL;
    if (session) {
        pthread_mutex_lock(&session->mu);
        drv = session->tls_driver;
        pthread_mutex_unlock(&session->mu);
    }
    if (!drv) {
        drv = utility_net_active_tls_driver();
    }
    return drv;
}

/* --- RFC 7838 Alt-Svc Per-Session Cache --- */

static void net_altsvc_recount_locked(utility_net_session_t *session) {
    size_t i;
    uint32_t cnt = 0;
    for (i = 0; i < NET_ALTSVC_MAX_ENTRIES; i++) {
        if (session->altsvc[i].used) {
            cnt++;
        }
    }
    session->stats.altsvc_entries = cnt;
}

static void net_altsvc_record(
    utility_net_session_t *session,
    const char *host,
    uint16_t port,
    const char *header_val
) {
    utility_http_altsvc_t parsed[8];
    size_t n = 0;
    size_t i;
    int clear_all = 0;
    int found_best = 0;
    utility_proto_t best_proto = UTILITY_PROTO_HTTP1_1;
    uint16_t best_port = port;
    uint32_t best_ma = 86400U;
    time_t now;

    if (!session || !host || !header_val || header_val[0] == '\0') {
        return;
    }
    if (utility_http_parse_altsvc(header_val, port, parsed, 8, &n) != UTILITY_SUCCESS || n == 0) {
        return;
    }

    for (i = 0; i < n; i++) {
        if (parsed[i].is_clear) {
            clear_all = 1;
            break;
        }
        if (utility_http_ascii_ieq(parsed[i].proto_id, "h3") ||
            strncmp(parsed[i].proto_id, "h3-", 3) == 0) {
            best_proto = UTILITY_PROTO_HTTP3;
            best_port = parsed[i].port ? parsed[i].port : port;
            best_ma = parsed[i].max_age_sec;
            found_best = 1;
            break; /* highest preference */
        }
        if (!found_best &&
            (utility_http_ascii_ieq(parsed[i].proto_id, "h2") ||
             utility_http_ascii_ieq(parsed[i].proto_id, "h2c"))) {
            best_proto = UTILITY_PROTO_HTTP2;
            best_port = parsed[i].port ? parsed[i].port : port;
            best_ma = parsed[i].max_age_sec;
            found_best = 1;
        }
    }

    now = time(NULL);
    pthread_mutex_lock(&session->mu);

    if (clear_all) {
        for (i = 0; i < NET_ALTSVC_MAX_ENTRIES; i++) {
            if (session->altsvc[i].used &&
                session->altsvc[i].port == port &&
                utility_http_ascii_ieq(session->altsvc[i].host, host)) {
                session->altsvc[i].used = 0;
            }
        }
        net_altsvc_recount_locked(session);
        pthread_mutex_unlock(&session->mu);
        return;
    }

    if (found_best) {
        size_t target = NET_ALTSVC_MAX_ENTRIES;
        size_t oldest_idx = 0;
        time_t oldest_exp = 0;
        int has_oldest = 0;

        for (i = 0; i < NET_ALTSVC_MAX_ENTRIES; i++) {
            if (session->altsvc[i].used &&
                session->altsvc[i].port == port &&
                utility_http_ascii_ieq(session->altsvc[i].host, host)) {
                target = i;
                break;
            }
            if (!session->altsvc[i].used && target == NET_ALTSVC_MAX_ENTRIES) {
                target = i;
            } else if (session->altsvc[i].used) {
                if (!has_oldest || session->altsvc[i].expires_at < oldest_exp) {
                    oldest_exp = session->altsvc[i].expires_at;
                    oldest_idx = i;
                    has_oldest = 1;
                }
            }
        }
        if (target == NET_ALTSVC_MAX_ENTRIES) {
            target = oldest_idx;
        }
        {
            size_t hlen = strlen(host);
            if (hlen >= sizeof(session->altsvc[target].host)) {
                hlen = sizeof(session->altsvc[target].host) - 1;
            }
            memcpy(session->altsvc[target].host, host, hlen);
            session->altsvc[target].host[hlen] = '\0';
            session->altsvc[target].port = port;
            session->altsvc[target].proto = best_proto;
            session->altsvc[target].alt_port = best_port;
            session->altsvc[target].expires_at = now + (time_t)(best_ma > 0 ? best_ma : 60U);
            session->altsvc[target].used = 1;
        }
        net_altsvc_recount_locked(session);
    }

    pthread_mutex_unlock(&session->mu);
}

int utility_net_session_lookup_altsvc(
    const utility_net_session_t *session,
    const char *host,
    uint16_t port,
    utility_proto_t *out_proto,
    uint16_t *out_alt_port
) {
    utility_net_session_t *mut_s;
    size_t i;
    time_t now;
    int found = 0;

    if (!session || !host) {
        return 0;
    }
    mut_s = (utility_net_session_t *)session;
    now = time(NULL);

    pthread_mutex_lock(&mut_s->mu);
    for (i = 0; i < NET_ALTSVC_MAX_ENTRIES; i++) {
        if (!mut_s->altsvc[i].used) {
            continue;
        }
        if (mut_s->altsvc[i].expires_at <= now) {
            mut_s->altsvc[i].used = 0;
            continue;
        }
        if (mut_s->altsvc[i].port == port &&
            utility_http_ascii_ieq(mut_s->altsvc[i].host, host)) {
            if (out_proto) *out_proto = mut_s->altsvc[i].proto;
            if (out_alt_port) *out_alt_port = mut_s->altsvc[i].alt_port;
            found = 1;
            break;
        }
    }
    net_altsvc_recount_locked(mut_s);
    pthread_mutex_unlock(&mut_s->mu);
    return found;
}

/* --- Non-blocking POSIX TCP & Unified Transport Helpers --- */

static int net_set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int net_poll_fd(int fd, short events, int timeout_ms) {
    struct pollfd pfd;
    int rc;

    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;

    do {
        rc = poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);

    if (rc <= 0) {
        return -1;
    }
    if (pfd.revents & (POLLERR | POLLNVAL)) {
        return -1;
    }
    return 0;
}

static int net_connect_tcp(const char *host, uint16_t port, int connect_timeout_ms) {
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *rp;
    char port_str[16];
    int sock = -1;
    int gai_rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    sprintf(port_str, "%u", (unsigned int)port);
    gai_rc = getaddrinfo(host, port_str, &hints, &res);
    if (gai_rc != 0 || !res) {
        return -1;
    }

    for (rp = res; rp != NULL; rp = rp->ai_next) {
        int fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        int rc;
        if (fd < 0) {
            continue;
        }
        if (net_set_nonblocking(fd) != 0) {
            close(fd);
            continue;
        }
        rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
        if (rc == 0) {
            sock = fd;
            break;
        }
        if (errno == EINPROGRESS) {
            int so_err = 0;
            socklen_t so_len = (socklen_t)sizeof(so_err);
            if (net_poll_fd(fd, POLLOUT, connect_timeout_ms) == 0 &&
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) == 0 &&
                so_err == 0) {
                sock = fd;
                break;
            }
        }
        close(fd);
    }

    freeaddrinfo(res);
    return sock;
}

static utility_error_t net_io_send_all(
    const utility_net_io_t *io,
    const char *buf,
    size_t len,
    int io_timeout_ms
) {
    size_t sent = 0;

    while (sent < len) {
        if (io->tls && io->tls->write) {
            int wb = 0;
            long n = io->tls->write(io->tls_ctx, buf + sent, len - sent, &wb);
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            if (wb) {
                if (net_poll_fd(io->fd, POLLOUT, io_timeout_ms) != 0) {
                    return UTILITY_ERR_NET;
                }
                continue;
            }
            return UTILITY_ERR_NET;
        } else {
            ssize_t n = send(io->fd, buf + sent, len - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (net_poll_fd(io->fd, POLLOUT, io_timeout_ms) != 0) {
                    return UTILITY_ERR_NET;
                }
                continue;
            }
            return UTILITY_ERR_NET;
        }
    }
    return UTILITY_SUCCESS;
}

/*
 * Returns >0 bytes read, 0 on clean EOF, or -1 on transport/timeout error.
 */
static long net_io_recv_some(
    const utility_net_io_t *io,
    unsigned char *buf,
    size_t cap,
    int io_timeout_ms
) {
    for (;;) {
        if (io->tls && io->tls->read) {
            int wb = 0;
            long n = io->tls->read(io->tls_ctx, buf, cap, &wb);
            if (n > 0) {
                return n;
            }
            if (n == 0 && !wb) {
                return 0;
            }
            if (wb) {
                if (net_poll_fd(io->fd, POLLIN, io_timeout_ms) != 0) {
                    return -1;
                }
                continue;
            }
            return -1;
        } else {
            ssize_t n = recv(io->fd, buf, cap, 0);
            if (n > 0) {
                return (long)n;
            }
            if (n == 0) {
                return 0;
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (net_poll_fd(io->fd, POLLIN, io_timeout_ms) != 0) {
                    return -1;
                }
                continue;
            }
            return -1;
        }
    }
}

/* --- Per-Session Keep-Alive Connection Pool --- */

static int net_pool_probe_alive(int fd) {
    struct pollfd pfd;
    int rc;

    if (fd < 0) {
        return 0;
    }
    pfd.fd = fd;
    pfd.events = POLLIN | POLLERR | POLLHUP;
    pfd.revents = 0;
    do {
        rc = poll(&pfd, 1, 0);
    } while (rc < 0 && errno == EINTR);

    if (rc < 0) {
        return 0;
    }
    /* On an idle keep-alive socket, any readiness means FIN, RST, or stray bytes */
    if (rc > 0 && pfd.revents != 0) {
        return 0;
    }
    return 1;
}

static int net_pool_acquire(
    utility_net_session_t *session,
    const char *host,
    uint16_t port,
    int is_https,
    utility_net_io_t *out_io
) {
    time_t now;

    net_io_reset(out_io);
    if (!session || !host) {
        return 0;
    }

    for (;;) {
        utility_net_io_t cand;
        int found = 0;
        int expired = 0;
        size_t i;

        net_io_reset(&cand);
        now = time(NULL);

        pthread_mutex_lock(&session->mu);
        for (i = 0; i < NET_POOL_MAX_SLOTS; i++) {
            if (!session->pool[i].used) {
                continue;
            }
            if (now - session->pool[i].last_used > NET_POOL_IDLE_TTL_SEC) {
                cand = session->pool[i].io;
                net_io_reset(&session->pool[i].io);
                session->pool[i].used = 0;
                if (session->stats.idle_sockets > 0) {
                    session->stats.idle_sockets--;
                }
                expired = 1;
                break;
            }
            if (session->pool[i].port == port &&
                session->pool[i].is_https == is_https &&
                utility_http_ascii_ieq(session->pool[i].host, host)) {
                cand = session->pool[i].io;
                net_io_reset(&session->pool[i].io);
                session->pool[i].used = 0;
                if (session->stats.idle_sockets > 0) {
                    session->stats.idle_sockets--;
                }
                found = 1;
                break;
            }
        }
        if (!found && !expired) {
            session->stats.pool_misses++;
        }
        pthread_mutex_unlock(&session->mu);

        if (expired) {
            net_io_close(&cand);
            continue;
        }
        if (!found) {
            return 0;
        }
        if (!net_pool_probe_alive(cand.fd)) {
            net_io_close(&cand);
            continue;
        }

        pthread_mutex_lock(&session->mu);
        session->stats.pool_hits++;
        pthread_mutex_unlock(&session->mu);

        *out_io = cand;
        return 1;
    }
}

static void net_pool_release(
    utility_net_session_t *session,
    const char *host,
    uint16_t port,
    int is_https,
    utility_net_io_t *io
) {
    utility_net_io_t evicted;
    int has_evicted = 0;
    size_t target = NET_POOL_MAX_SLOTS;
    size_t oldest_idx = 0;
    time_t oldest_ts = 0;
    int has_oldest = 0;
    size_t i;
    size_t hlen;

    if (!io || io->fd < 0) {
        return;
    }
    if (!session || !host) {
        net_io_close(io);
        return;
    }

    net_io_reset(&evicted);

    pthread_mutex_lock(&session->mu);
    for (i = 0; i < NET_POOL_MAX_SLOTS; i++) {
        if (!session->pool[i].used) {
            target = i;
            break;
        }
        if (!has_oldest || session->pool[i].last_used < oldest_ts) {
            oldest_ts = session->pool[i].last_used;
            oldest_idx = i;
            has_oldest = 1;
        }
    }

    if (target == NET_POOL_MAX_SLOTS) {
        target = oldest_idx;
        evicted = session->pool[target].io;
        net_io_reset(&session->pool[target].io);
        has_evicted = 1;
        if (session->stats.idle_sockets > 0) {
            session->stats.idle_sockets--;
        }
    }

    hlen = strlen(host);
    if (hlen >= sizeof(session->pool[target].host)) {
        hlen = sizeof(session->pool[target].host) - 1;
    }
    memcpy(session->pool[target].host, host, hlen);
    session->pool[target].host[hlen] = '\0';
    session->pool[target].port = port;
    session->pool[target].is_https = is_https;
    session->pool[target].io = *io;
    session->pool[target].last_used = time(NULL);
    session->pool[target].used = 1;
    session->stats.idle_sockets++;
    pthread_mutex_unlock(&session->mu);

    net_io_reset(io);
    if (has_evicted) {
        net_io_close(&evicted);
    }
}

/* --- Transport Open Helper (TCP + Optional Pluggable TLS 1.3 ALPN) --- */

static utility_error_t net_open_transport(
    const utility_http_url_t *url,
    const utility_tls_driver_t *tls_drv,
    utility_proto_t desired_proto,
    int conn_timeout_ms,
    utility_net_io_t *out_io,
    utility_proto_t *out_negotiated_proto
) {
    int fd;

    net_io_reset(out_io);
    if (out_negotiated_proto) {
        *out_negotiated_proto = UTILITY_PROTO_HTTP1_1;
    }

    if (url->is_https) {
        if (!tls_drv || !tls_drv->connect || !tls_drv->read || !tls_drv->write) {
            return UTILITY_ERR_NOT_IMPLEMENTED;
        }
    }

    fd = net_connect_tcp(url->host, url->port, conn_timeout_ms);
    if (fd < 0) {
        return UTILITY_ERR_NET;
    }

    if (url->is_https) {
        void *tls_ctx = NULL;
        utility_proto_t alpn = UTILITY_PROTO_HTTP1_1;
        utility_error_t rc;

        rc = tls_drv->connect(fd, url->host, desired_proto, conn_timeout_ms, &tls_ctx, &alpn);
        if (rc != UTILITY_SUCCESS) {
            close(fd);
            return rc;
        }
        out_io->fd = fd;
        out_io->tls = tls_drv;
        out_io->tls_ctx = tls_ctx;
        if (out_negotiated_proto) {
            *out_negotiated_proto = alpn;
        }
        return UTILITY_SUCCESS;
    }

    out_io->fd = fd;
    if (out_negotiated_proto) {
        *out_negotiated_proto = (desired_proto == UTILITY_PROTO_HTTP2)
            ? UTILITY_PROTO_HTTP2
            : UTILITY_PROTO_HTTP1_1;
    }
    return UTILITY_SUCCESS;
}

/* Progress-observing pass-through sink used inside posix_driver_execute */
typedef struct {
    utility_sink_fn           downstream;
    void                     *downstream_ctx;
    utility_progress_fn       progress_cb;
    void                     *progress_ctx;
    const utility_http_fsm_t *fsm;
    uint64_t                  done;
} net_progress_sink_t;

static long net_progress_sink_write(const void *buf, size_t len, void *ctx) {
    net_progress_sink_t *ps = (net_progress_sink_t *)ctx;
    long rc = 0;

    /* Never forward redirect response bodies (e.g. 302 Found HTML) to caller sink */
    if (ps->fsm && utility_http_fsm_is_redirect(ps->fsm)) {
        return (buf == NULL && len == 0) ? (long)UTILITY_SUCCESS : (long)len;
    }

    if (buf == NULL && len == 0) {
        if (ps->downstream) {
            rc = ps->downstream(NULL, 0, ps->downstream_ctx);
            if (rc < 0) {
                return rc;
            }
        }
        if (ps->progress_cb) {
            uint64_t tot = (ps->fsm && ps->fsm->has_content_length) ? ps->fsm->content_length : ps->done;
            ps->progress_cb(ps->done, tot, ps->progress_ctx);
        }
        return (long)UTILITY_SUCCESS;
    }

    if (ps->downstream) {
        rc = ps->downstream(buf, len, ps->downstream_ctx);
        if (rc < 0) {
            return rc;
        }
    }
    ps->done += (uint64_t)len;
    if (ps->progress_cb) {
        uint64_t tot = (ps->fsm && ps->fsm->has_content_length) ? ps->fsm->content_length : 0;
        ps->progress_cb(ps->done, tot, ps->progress_ctx);
    }
    return (long)len;
}

static int net_is_redirect_status(int status_code) {
    return status_code == 301 || status_code == 302 ||
           status_code == 303 || status_code == 307 || status_code == 308;
}

/* --- Single-Request Execution (HTTP/1.1 Keep-Alive + HTTP/2 + TLS ALPN) --- */

static utility_error_t posix_driver_execute(
    utility_net_session_t *session,
    const utility_net_req_t *req,
    utility_net_resp_t *resp
) {
    utility_http_url_t cur_url;
    utility_http_header_t filtered_hdrs[64];
    size_t filtered_cnt = 0;
    const char *method;
    int max_redir;
    int conn_to;
    int io_to;
    int redir_count = 0;
    int stripped_sensitive = 0;
    utility_error_t rc;
    size_t i;

    if (!session || !req || !req->url) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (resp) {
        memset(resp, 0, sizeof(*resp));
        resp->negotiated_proto = UTILITY_PROTO_HTTP1_1;
        resp->error = UTILITY_SUCCESS;
    }

    /* HTTP/3 requires a QUIC TLS 1.3 driver (honest cryptographic boundary) */
    if (session->preferred_proto == UTILITY_PROTO_HTTP3) {
        const utility_tls_driver_t *tls_check = net_session_effective_tls(session);
        if (!tls_check || !tls_check->supports_http3) {
            if (resp) resp->error = UTILITY_ERR_NOT_IMPLEMENTED;
            return UTILITY_ERR_NOT_IMPLEMENTED;
        }
    }

    rc = utility_http_parse_url(req->url, &cur_url);
    if (rc != UTILITY_SUCCESS) {
        if (resp) resp->error = rc;
        return rc;
    }

    method = (req->method && req->method[0] != '\0') ? req->method : "GET";
    max_redir = (req->max_redirects > 0) ? req->max_redirects : UTILITY_NET_DEFAULT_MAX_REDIRECTS;
    conn_to = (req->connect_timeout_ms > 0) ? req->connect_timeout_ms : session->cfg.connect_timeout_ms;
    io_to = (req->io_timeout_ms > 0) ? req->io_timeout_ms : session->cfg.io_timeout_ms;
    if (conn_to <= 0) conn_to = 15000;
    if (io_to <= 0) io_to = 30000;

    for (;;) {
        const utility_tls_driver_t *tls_drv = net_session_effective_tls(session);
        int is_head = utility_http_ascii_ieq(method, "HEAD");
        int is_idempotent = is_head || utility_http_ascii_ieq(method, "GET");
        int try_h2_direct = (!cur_url.is_https && session->preferred_proto == UTILITY_PROTO_HTTP2);
        int try_tls_alpn_h2 = (cur_url.is_https && tls_drv && tls_drv->supports_http2 &&
                               session->preferred_proto != UTILITY_PROTO_HTTP1_1);
        utility_net_io_t io;
        utility_proto_t negotiated = UTILITY_PROTO_HTTP1_1;
        int reused_from_pool = 0;
        int attempt;

        net_io_reset(&io);

        /* Never silently downgrade https:// to plaintext HTTP */
        if (cur_url.is_https &&
            (!tls_drv || !tls_drv->connect || !tls_drv->read || !tls_drv->write)) {
            if (resp) resp->error = UTILITY_ERR_NOT_IMPLEMENTED;
            return UTILITY_ERR_NOT_IMPLEMENTED;
        }

        /* Path A: HTTP/2 (cleartext h2c or TLS ALPN h2) */
        if (try_h2_direct || try_tls_alpn_h2) {
            utility_proto_t desired = (try_h2_direct || session->preferred_proto == UTILITY_PROTO_HTTP2)
                ? UTILITY_PROTO_HTTP2
                : UTILITY_PROTO_AUTO;

            rc = net_open_transport(&cur_url, tls_drv, desired, conn_to, &io, &negotiated);
            if (rc != UTILITY_SUCCESS) {
                if (resp) resp->error = rc;
                return rc;
            }

            if (negotiated == UTILITY_PROTO_HTTP2) {
                utility_h2_req_item_t item;
                utility_net_resp_t hop_resp;

                memset(&item, 0, sizeof(item));
                memset(&hop_resp, 0, sizeof(hop_resp));
                item.req = req;
                item.url = cur_url;
                item.method = method;
                item.strip_sensitive = stripped_sensitive;
                item.resp = &hop_resp;

                rc = utility_h2_execute_batch(&io, &item, 1, io_to, NULL);
                net_io_close(&io);

                if (item.has_alt_svc) {
                    net_altsvc_record(session, cur_url.host, cur_url.port, item.alt_svc);
                }
                if (rc != UTILITY_SUCCESS) {
                    if (resp) {
                        *resp = hop_resp;
                        resp->error = rc;
                    }
                    return rc;
                }
                if (net_is_redirect_status(hop_resp.status_code) && item.location[0] != '\0') {
                    utility_http_url_t next_url;
                    int cross_origin = 0;

                    if (redir_count >= max_redir) {
                        if (resp) {
                            resp->status_code = hop_resp.status_code;
                            resp->redirects_followed = redir_count;
                            resp->error = UTILITY_ERR_PROTOCOL;
                        }
                        return UTILITY_ERR_PROTOCOL;
                    }
                    rc = utility_http_resolve_redirect(&cur_url, item.location, &next_url, &cross_origin);
                    if (rc != UTILITY_SUCCESS) {
                        if (resp) resp->error = rc;
                        return rc;
                    }
                    if (cross_origin) {
                        stripped_sensitive = 1;
                    }
                    if (hop_resp.status_code == 303 && !is_head) {
                        method = "GET";
                    }
                    cur_url = next_url;
                    redir_count++;
                    continue;
                }
                if (resp) {
                    *resp = hop_resp;
                    resp->negotiated_proto = UTILITY_PROTO_HTTP2;
                    resp->redirects_followed = redir_count;
                    resp->error = UTILITY_SUCCESS;
                }
                return UTILITY_SUCCESS;
            }
            /* TLS ALPN negotiated HTTP/1.1: fall through reusing already-open io! */
        }

        /* Path B: HTTP/1.1 with per-session keep-alive pool + Guardrail 1 retry */
        filtered_cnt = 0;
        if (req->headers && req->header_count > 0) {
            for (i = 0; i < req->header_count && filtered_cnt < 64; i++) {
                if (stripped_sensitive && utility_http_is_sensitive_header(req->headers[i].name)) {
                    continue;
                }
                filtered_hdrs[filtered_cnt++] = req->headers[i];
            }
        }

        {
            char req_buf[8192];
            size_t req_len = 0;
            utility_http_fsm_t fsm;
            int peer_closed = 0;

            rc = utility_http_format_request(
                req_buf, sizeof(req_buf), &req_len,
                method, &cur_url,
                filtered_cnt > 0 ? filtered_hdrs : NULL, filtered_cnt,
                req->range_start,
                1 /* Request HTTP/1.1 keep-alive for connection pooling */
            );
            if (rc != UTILITY_SUCCESS) {
                net_io_close(&io);
                if (resp) resp->error = rc;
                return rc;
            }

            for (attempt = 0; attempt < 2; attempt++) {
                unsigned char io_buf[UTILITY_NET_IO_BUF_SZ];
                net_progress_sink_t psink;
                int any_bytes_read = 0;
                int should_retry = 0;

                peer_closed = 0;

                if (io.fd < 0) {
                    if (attempt == 0 &&
                        net_pool_acquire(session, cur_url.host, cur_url.port, cur_url.is_https, &io)) {
                        reused_from_pool = 1;
                    } else {
                        reused_from_pool = 0;
                        rc = net_open_transport(
                            &cur_url, tls_drv, UTILITY_PROTO_HTTP1_1, conn_to, &io, &negotiated
                        );
                        if (rc != UTILITY_SUCCESS) {
                            if (resp) resp->error = rc;
                            return rc;
                        }
                    }
                }

                rc = net_io_send_all(&io, req_buf, req_len, io_to);
                if (rc != UTILITY_SUCCESS) {
                    net_io_close(&io);
                    if (attempt == 0 && reused_from_pool && is_idempotent) {
                        pthread_mutex_lock(&session->mu);
                        session->stats.stale_retries++;
                        pthread_mutex_unlock(&session->mu);
                        reused_from_pool = 0;
                        continue;
                    }
                    if (resp) resp->error = rc;
                    return rc;
                }

                memset(&psink, 0, sizeof(psink));
                psink.downstream = req->body_sink;
                psink.downstream_ctx = req->body_sink_ctx;
                psink.progress_cb = req->progress_cb;
                psink.progress_ctx = req->progress_ctx;
                psink.fsm = &fsm;

                utility_http_fsm_init(
                    &fsm,
                    is_head,
                    (req->body_sink || req->progress_cb) ? net_progress_sink_write : NULL,
                    &psink,
                    req->header_cb,
                    req->header_cb_ctx
                );

                rc = UTILITY_SUCCESS;
                while (!utility_http_fsm_is_done(&fsm) && !utility_http_fsm_is_error(&fsm)) {
                    long n;
                    size_t consumed = 0;

                    n = net_io_recv_some(&io, io_buf, sizeof(io_buf), io_to);
                    if (n < 0) {
                        if (attempt == 0 && reused_from_pool && is_idempotent && !any_bytes_read) {
                            should_retry = 1;
                        }
                        rc = UTILITY_ERR_NET;
                        break;
                    }
                    if (n == 0) {
                        peer_closed = 1;
                        if (attempt == 0 && reused_from_pool && is_idempotent && !any_bytes_read) {
                            should_retry = 1;
                            rc = UTILITY_ERR_NET;
                        } else {
                            rc = utility_http_fsm_eof(&fsm);
                        }
                        break;
                    }

                    any_bytes_read = 1;

                    if (utility_sm_state(&fsm.sm) != UTILITY_HTTP_ST_STATUS_LINE &&
                        utility_http_fsm_is_redirect(&fsm)) {
                        fsm.body_sink = NULL;
                    }

                    rc = utility_http_fsm_feed(&fsm, io_buf, (size_t)n, &consumed);
                    if (rc != UTILITY_SUCCESS) {
                        break;
                    }
                }

                if (should_retry) {
                    net_io_close(&io);
                    pthread_mutex_lock(&session->mu);
                    session->stats.stale_retries++;
                    pthread_mutex_unlock(&session->mu);
                    reused_from_pool = 0;
                    continue;
                }

                if (rc == UTILITY_SUCCESS && fsm.keep_alive && !peer_closed) {
                    net_pool_release(session, cur_url.host, cur_url.port, cur_url.is_https, &io);
                } else {
                    net_io_close(&io);
                }
                break;
            }

            if (rc != UTILITY_SUCCESS) {
                if (resp) {
                    resp->status_code = fsm.status_code;
                    resp->error = rc;
                }
                return rc;
            }

            if (fsm.has_alt_svc) {
                net_altsvc_record(session, cur_url.host, cur_url.port, fsm.alt_svc);
            }

            if (utility_http_fsm_is_redirect(&fsm)) {
                utility_http_url_t next_url;
                int cross_origin = 0;

                if (redir_count >= max_redir) {
                    if (resp) {
                        resp->status_code = fsm.status_code;
                        resp->redirects_followed = redir_count;
                        resp->error = UTILITY_ERR_PROTOCOL;
                    }
                    return UTILITY_ERR_PROTOCOL;
                }
                rc = utility_http_resolve_redirect(&cur_url, fsm.location, &next_url, &cross_origin);
                if (rc != UTILITY_SUCCESS) {
                    if (resp) resp->error = rc;
                    return rc;
                }
                if (cross_origin) {
                    stripped_sensitive = 1;
                }
                if (fsm.status_code == 303 && !is_head) {
                    method = "GET";
                }
                cur_url = next_url;
                redir_count++;
                continue;
            }

            if (resp) {
                resp->status_code = fsm.status_code;
                resp->negotiated_proto = UTILITY_PROTO_HTTP1_1;
                resp->content_length = fsm.has_content_length ? fsm.content_length : fsm.body_bytes_received;
                resp->bytes_received = fsm.body_bytes_received;
                resp->redirects_followed = redir_count;
                resp->error = UTILITY_SUCCESS;
            }
            return UTILITY_SUCCESS;
        }
    }
}

/* --- POSIX pthread Worker Pool & HTTP/2 Single-Socket Multiplex Batch --- */

typedef struct {
    utility_net_session_t   *session;
    const utility_net_req_t *reqs;
    utility_net_resp_t      *resps;
    size_t                   count;
    size_t                   next_idx;
    pthread_mutex_t          mu;
} net_batch_pool_t;

static void *net_batch_worker(void *arg) {
    net_batch_pool_t *pool = (net_batch_pool_t *)arg;

    for (;;) {
        size_t idx;
        utility_net_resp_t local_resp;
        utility_error_t rc;

        pthread_mutex_lock(&pool->mu);
        if (pool->next_idx >= pool->count) {
            pthread_mutex_unlock(&pool->mu);
            break;
        }
        idx = pool->next_idx++;
        pthread_mutex_unlock(&pool->mu);

        rc = posix_driver_execute(pool->session, &pool->reqs[idx], &local_resp);
        if (pool->resps) {
            pool->resps[idx] = local_resp;
            pool->resps[idx].error = rc;
        }
    }
    return NULL;
}

static int net_batch_can_h2_mux(
    utility_net_session_t *session,
    const utility_net_req_t *reqs,
    size_t count,
    utility_http_url_t *out_origin,
    const utility_tls_driver_t **out_tls_drv
) {
    const utility_tls_driver_t *tls_drv;
    size_t i;

    if (!session || !reqs || count == 0 || !reqs[0].url) {
        return 0;
    }
    if (utility_http_parse_url(reqs[0].url, out_origin) != UTILITY_SUCCESS) {
        return 0;
    }
    tls_drv = net_session_effective_tls(session);
    if (out_tls_drv) {
        *out_tls_drv = tls_drv;
    }

    if (!out_origin->is_https) {
        if (session->preferred_proto != UTILITY_PROTO_HTTP2) {
            return 0;
        }
    } else {
        if (!tls_drv || !tls_drv->supports_http2 ||
            session->preferred_proto == UTILITY_PROTO_HTTP1_1) {
            return 0;
        }
    }

    for (i = 1; i < count; i++) {
        utility_http_url_t u;
        if (!reqs[i].url || utility_http_parse_url(reqs[i].url, &u) != UTILITY_SUCCESS) {
            return 0;
        }
        if (u.is_https != out_origin->is_https ||
            u.port != out_origin->port ||
            !utility_http_ascii_ieq(u.host, out_origin->host)) {
            return 0;
        }
    }
    return 1;
}

static utility_error_t posix_driver_execute_batch(
    utility_net_session_t *session,
    const utility_net_req_t *reqs,
    utility_net_resp_t *resps,
    size_t count
) {
    utility_http_url_t origin;
    const utility_tls_driver_t *tls_drv = NULL;
    int nthreads;
    size_t i;
    utility_error_t first_err = UTILITY_SUCCESS;

    if (!session || !reqs) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (count == 0) {
        return UTILITY_SUCCESS;
    }

    /* Same-origin HTTP/2 single-socket multiplexing with SETTINGS pacing */
    if (count > 1 && net_batch_can_h2_mux(session, reqs, count, &origin, &tls_drv)) {
        utility_net_io_t io;
        utility_proto_t alpn = UTILITY_PROTO_HTTP1_1;
        int conn_to = (reqs[0].connect_timeout_ms > 0) ? reqs[0].connect_timeout_ms : session->cfg.connect_timeout_ms;
        int io_to = (reqs[0].io_timeout_ms > 0) ? reqs[0].io_timeout_ms : session->cfg.io_timeout_ms;
        utility_error_t rc;

        if (conn_to <= 0) conn_to = 15000;
        if (io_to <= 0) io_to = 30000;

        rc = net_open_transport(&origin, tls_drv, UTILITY_PROTO_HTTP2, conn_to, &io, &alpn);
        if (rc != UTILITY_SUCCESS) {
            if (resps) {
                for (i = 0; i < count; i++) {
                    memset(&resps[i], 0, sizeof(resps[i]));
                    resps[i].error = rc;
                }
            }
            return rc;
        }

        if (alpn == UTILITY_PROTO_HTTP2) {
            utility_h2_req_item_t *items;
            utility_net_resp_t *local_resps;

            items = (utility_h2_req_item_t *)calloc(count, sizeof(*items));
            local_resps = (utility_net_resp_t *)calloc(count, sizeof(*local_resps));
            if (!items || !local_resps) {
                free(items);
                free(local_resps);
                net_io_close(&io);
                return UTILITY_ERROR_MEMORY_ALLOCATION;
            }

            for (i = 0; i < count; i++) {
                items[i].req = &reqs[i];
                utility_http_parse_url(reqs[i].url, &items[i].url);
                items[i].method = (reqs[i].method && reqs[i].method[0] != '\0') ? reqs[i].method : "GET";
                items[i].resp = &local_resps[i];
            }

            rc = utility_h2_execute_batch(&io, items, count, io_to, NULL);
            net_io_close(&io);

            for (i = 0; i < count; i++) {
                if (items[i].has_alt_svc) {
                    net_altsvc_record(session, items[i].url.host, items[i].url.port, items[i].alt_svc);
                }
                if (resps) {
                    resps[i] = local_resps[i];
                }
                if (local_resps[i].error != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
                    first_err = local_resps[i].error;
                }
            }
            if (rc != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
                first_err = rc;
            }

            free(items);
            free(local_resps);
            return first_err;
        }

        /* TLS ALPN chose HTTP/1.1 instead of HTTP/2: fall back to pthread pool */
        net_io_close(&io);
    }

    nthreads = session->cfg.max_threads;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > UTILITY_CFG_MAX_THREADS) nthreads = UTILITY_CFG_MAX_THREADS;
    if ((size_t)nthreads > count) nthreads = (int)count;

    if (nthreads == 1) {
        for (i = 0; i < count; i++) {
            utility_net_resp_t tmp;
            utility_error_t rc = posix_driver_execute(session, &reqs[i], &tmp);
            if (resps) {
                resps[i] = tmp;
                resps[i].error = rc;
            }
            if (rc != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
                first_err = rc;
            }
        }
        return first_err;
    }

    {
        net_batch_pool_t pool;
        pthread_t tids[UTILITY_CFG_MAX_THREADS];
        int spawned = 0;
        int t;

        memset(&pool, 0, sizeof(pool));
        pool.session = session;
        pool.reqs = reqs;
        pool.resps = resps;
        pool.count = count;
        pool.next_idx = 0;
        pthread_mutex_init(&pool.mu, NULL);

        for (t = 0; t < nthreads; t++) {
            if (pthread_create(&tids[t], NULL, net_batch_worker, &pool) == 0) {
                spawned++;
            } else {
                break;
            }
        }
        if (spawned == 0) {
            net_batch_worker(&pool);
        } else {
            for (t = 0; t < spawned; t++) {
                pthread_join(tids[t], NULL);
            }
        }
        pthread_mutex_destroy(&pool.mu);

        if (resps) {
            for (i = 0; i < count; i++) {
                if (resps[i].error != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
                    first_err = resps[i].error;
                }
            }
        }
    }
    return first_err;
}

utility_error_t utility_net_execute(
    utility_net_session_t *session,
    const utility_net_req_t *req,
    utility_net_resp_t *resp
) {
    const utility_net_driver_t *drv = utility_net_active_driver();
    if (!drv || !drv->execute) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    return drv->execute(session, req, resp);
}

utility_error_t utility_net_execute_batch(
    utility_net_session_t *session,
    const utility_net_req_t *reqs,
    utility_net_resp_t *resps,
    size_t count
) {
    const utility_net_driver_t *drv = utility_net_active_driver();
    if (!drv) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    if (drv->execute_batch) {
        return drv->execute_batch(session, reqs, resps, count);
    }
    {
        size_t i;
        utility_error_t first_err = UTILITY_SUCCESS;
        for (i = 0; i < count; i++) {
            utility_net_resp_t tmp;
            utility_error_t rc = drv->execute(session, &reqs[i], &tmp);
            if (resps) {
                resps[i] = tmp;
                resps[i].error = rc;
            }
            if (rc != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
                first_err = rc;
            }
        }
        return first_err;
    }
}

/* --- Distro-Blind Multithreaded Package/Repo File Downloader --- */

typedef struct {
    utility_net_session_t *session;
    utility_dl_job_t      *jobs;
    size_t                 count;
    size_t                 next_idx;
    utility_progress_fn    progress_cb;
    void                  *progress_ctx;
    uint64_t               total_done;
    uint64_t               total_expected;
    pthread_mutex_t        mu;
} repo_dl_pool_t;

typedef struct {
    repo_dl_pool_t *pool;
    uint64_t        last_reported;
} repo_dl_prog_ctx_t;

static void repo_dl_job_progress(uint64_t done, uint64_t total, void *ctx) {
    repo_dl_prog_ctx_t *pctx = (repo_dl_prog_ctx_t *)ctx;
    uint64_t delta;
    uint64_t agg_done;
    uint64_t agg_total;

    (void)total;
    if (!pctx || !pctx->pool || !pctx->pool->progress_cb) {
        return;
    }
    if (done <= pctx->last_reported) {
        return;
    }
    delta = done - pctx->last_reported;
    pctx->last_reported = done;

    pthread_mutex_lock(&pctx->pool->mu);
    pctx->pool->total_done += delta;
    agg_done = pctx->pool->total_done;
    agg_total = pctx->pool->total_expected;
    pthread_mutex_unlock(&pctx->pool->mu);

    pctx->pool->progress_cb(agg_done, agg_total, pctx->pool->progress_ctx);
}

static utility_error_t repo_download_one(repo_dl_pool_t *pool, utility_dl_job_t *job) {
    char part_path[UTILITY_CFG_PATH_MAX + 8];
    int fd;
    utility_fd_sink_t fdsink;
    utility_sha256_sink_t shasink;
    utility_net_req_t req;
    utility_net_resp_t resp;
    repo_dl_prog_ctx_t pctx;
    utility_error_t rc;
    size_t dlen;

    if (!job || !job->url || !job->dest_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    dlen = strlen(job->dest_path);
    if (dlen + 6 >= sizeof(part_path)) {
        job->result = UTILITY_ERROR_BUFFER_OVERFLOW;
        return job->result;
    }
    memcpy(part_path, job->dest_path, dlen);
    memcpy(part_path + dlen, ".part", 6);

    fd = open(part_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        job->result = UTILITY_ERROR;
        return job->result;
    }

    utility_fd_sink_init(&fdsink, fd, 0);
    utility_sha256_sink_init(&shasink, utility_fd_sink_write, &fdsink, job->expected_sha256);

    memset(&req, 0, sizeof(req));
    req.method = "GET";
    req.url = job->url;
    req.body_sink = utility_sha256_sink_write;
    req.body_sink_ctx = &shasink;

    pctx.pool = pool;
    pctx.last_reported = 0;
    if (pool->progress_cb) {
        req.progress_cb = repo_dl_job_progress;
        req.progress_ctx = &pctx;
    }

    rc = utility_net_execute(pool->session, &req, &resp);
    close(fd);

    job->http_status = resp.status_code;
    job->bytes_written = fdsink.bytes_written;
    if (shasink.finalized) {
        memcpy(job->actual_sha256, shasink.hex, 65);
    }

    if (rc != UTILITY_SUCCESS) {
        unlink(part_path);
        job->result = rc;
        return rc;
    }
    if (resp.status_code != 200 && resp.status_code != 206) {
        unlink(part_path);
        job->result = UTILITY_ERR_NET;
        return UTILITY_ERR_NET;
    }
    if (rename(part_path, job->dest_path) != 0) {
        unlink(part_path);
        job->result = UTILITY_ERROR;
        return UTILITY_ERROR;
    }

    job->result = UTILITY_SUCCESS;
    return UTILITY_SUCCESS;
}

static void *repo_dl_worker(void *arg) {
    repo_dl_pool_t *pool = (repo_dl_pool_t *)arg;

    for (;;) {
        size_t idx;
        pthread_mutex_lock(&pool->mu);
        if (pool->next_idx >= pool->count) {
            pthread_mutex_unlock(&pool->mu);
            break;
        }
        idx = pool->next_idx++;
        pthread_mutex_unlock(&pool->mu);

        repo_download_one(pool, &pool->jobs[idx]);
    }
    return NULL;
}

utility_error_t utility_repo_download_multiple(
    const utility_tri_cfg_t *cfg,
    utility_dl_job_t *jobs,
    size_t job_count,
    utility_progress_fn progress_cb,
    void *progress_ctx
) {
    utility_net_session_t *session;
    repo_dl_pool_t pool;
    size_t i;
    int nthreads;
    utility_error_t first_err = UTILITY_SUCCESS;

    if (!jobs && job_count > 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (job_count == 0) {
        return UTILITY_SUCCESS;
    }

    session = utility_net_session_create(cfg, UTILITY_PROTO_AUTO);
    if (!session) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }

    memset(&pool, 0, sizeof(pool));
    pool.session = session;
    pool.jobs = jobs;
    pool.count = job_count;
    pool.next_idx = 0;
    pool.progress_cb = progress_cb;
    pool.progress_ctx = progress_ctx;
    for (i = 0; i < job_count; i++) {
        pool.total_expected += jobs[i].expected_size;
        jobs[i].result = UTILITY_ERROR;
        jobs[i].actual_sha256[0] = '\0';
    }
    pthread_mutex_init(&pool.mu, NULL);

    nthreads = session->cfg.max_threads;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > UTILITY_CFG_MAX_THREADS) nthreads = UTILITY_CFG_MAX_THREADS;
    if ((size_t)nthreads > job_count) nthreads = (int)job_count;

    if (nthreads == 1) {
        repo_dl_worker(&pool);
    } else {
        pthread_t tids[UTILITY_CFG_MAX_THREADS];
        int spawned = 0;
        int t;
        for (t = 0; t < nthreads; t++) {
            if (pthread_create(&tids[t], NULL, repo_dl_worker, &pool) == 0) {
                spawned++;
            } else {
                break;
            }
        }
        if (spawned == 0) {
            repo_dl_worker(&pool);
        } else {
            for (t = 0; t < spawned; t++) {
                pthread_join(tids[t], NULL);
            }
        }
    }

    pthread_mutex_destroy(&pool.mu);
    utility_net_session_destroy(session);

    for (i = 0; i < job_count; i++) {
        if (jobs[i].result != UTILITY_SUCCESS && first_err == UTILITY_SUCCESS) {
            first_err = jobs[i].result;
        }
    }
    return first_err;
}
