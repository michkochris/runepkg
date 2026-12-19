/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Internal FFI Bridge Header (C89 <-> C++20)
 *
 * - Filename:    omni_bridge.h
 * - Layer Tier:  Tier 2 (Internal ABI Bridge)
 * - Language:    ANSI C89 / C++20 Compatible
 * - Description: Declares flat extern "C" bindings connecting C89 dispatch,
 *                Echelon init, dual-pipeline binary autocomplete engine, and
 *                Horizon multi-protocol networking lifecycle.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_BRIDGE_H
#define OMNI_BRIDGE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tier 1: C89 Core Entry Points */
int omni_solaris_main(int argc, char **argv); /* PID 1 Init */
int omni_orbit_main(int argc, char **argv);   /* Mount & FS */
int omni_vanguard_main(int argc, char **argv);/* Modules */
int omni_vector_main(int argc, char **argv);  /* Process control */
int omni_matrix_main(int argc, char **argv);  /* Coreutils */

/* Tier 2: C++20 Heavy Lifter FFI Entry Points */
int omni_nebula_main(int argc, char **argv);  /* Shell / Omniash */
int omni_pulsar_main(int argc, char **argv);  /* Tar / Archive */
int omni_quasar_main(int argc, char **argv);  /* SIMD Grep & Sed */
int omni_horizon_main(int argc, char **argv); /* Vi / Less */
int omni_ion_main(int argc, char **argv);     /* Network / Wget */
int omni_titan_main(int argc, char **argv);   /* Supervisor CLI */
int omni_titan_daemon(void);                  /* Supervisor Daemon (from Tier 1) */
int omni_tui_main(int argc, char **argv);     /* ANSI TUI & ASCII Art */

/* Dual-Pipeline Binary Autocomplete FFI (Zero-Ownership Callback Sink) */
#define OMNI_CAND_APPLET 1  /* Built-in Omnivault applet (.rodata, omni_index.cc) */
#define OMNI_CAND_BIN    2  /* External host $PATH binary (omni_completion.c)   */
#define OMNI_CAND_PATH   3  /* Filesystem path (omni_completion.c)              */

/* Return 0 to continue receiving candidates, non-zero to stop early */
typedef int (*omni_complete_cb)(const char *candidate, unsigned char kind, void *ctx);

/* Pipeline 1: C++20 .rodata built-in applets */
int omni_index_complete(const char *prefix, omni_complete_cb cb, void *ctx);

/* Pipeline 2: C89 external $PATH binaries & filesystem paths */
int omni_completion_query_bins(const char *prefix, omni_complete_cb cb, void *ctx);
int omni_completion_query_paths(const char *partial, omni_complete_cb cb, void *ctx);
void omni_completion_set_callback(omni_complete_cb cb, void *ctx, unsigned char kind);

/* Horizon Multi-Protocol Streaming FFI Boundary */
/* Opaque session handle for multi-protocol horizon streaming */
typedef struct horizon_session horizon_session_t;

/* Protocol selection and auto-negotiation */
typedef enum {
    HZN_PROTO_AUTO = 0,
    HZN_PROTO_HTTP1_1 = 1,
    HZN_PROTO_HTTP2 = 2,
    HZN_PROTO_HTTP3 = 3
} horizon_proto_t;

/* Status and error codes */
typedef enum {
    HZN_OK = 0,
    HZN_ERR_INVALID_ARG = -1,
    HZN_ERR_OUT_OF_MEMORY = -2,
    HZN_ERR_SOCKET = -3,
    HZN_ERR_TIMEOUT = -4,
    HZN_ERR_TLS = -5,
    HZN_ERR_PROTOCOL = -6,
    HZN_ERR_UNSUPPORTED_PROTO = -7,
    HZN_ERR_CANCELLED = -8
} horizon_status_t;

/* Structured header pair */
typedef struct {
    const char *name;
    const char *value;
} horizon_header_t;

/* Callbacks */
typedef int (*horizon_header_fn)(const char *name, const char *value, void *user_data);
typedef size_t (*horizon_data_sink_fn)(const uint8_t *data, size_t len, void *user_data);

/* Request configuration */
typedef struct {
    const char *url;
    const char *method; /* "GET", "POST", etc. */
    horizon_proto_t preferred_proto;
    int timeout_ms;
    bool follow_redirects;
} horizon_req_t;

/* Core Horizon FFI lifecycle API */
horizon_session_t *horizon_session_create(void);
void horizon_session_destroy(horizon_session_t *session);

horizon_status_t horizon_session_submit(
    horizon_session_t *session,
    const horizon_req_t *req,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data
);

horizon_status_t horizon_session_run(horizon_session_t *session);
void horizon_session_cancel(horizon_session_t *session);

/* Rescue Beacon C89 HTTP Client Floor */
horizon_status_t omni_beacon_get(
    const char *host,
    const char *port,
    const char *path,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data,
    int timeout_ms
);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_BRIDGE_H */
