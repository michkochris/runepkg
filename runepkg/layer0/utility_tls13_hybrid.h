/******************************************************************************
- Filename:    utility_tls13_hybrid.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Companion diagnostics & wire-test declarations for the drop-in
               RFC 10024 Hybrid Post-Quantum TLS 1.3 driver
               (X25519MLKEM768 + X25519 fallback + HRR).
               Leaves utility_tls13.h and utility_tls13.c 100% untouched.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_TLS13_HYBRID_H
#define UTILITY_TLS13_HYBRID_H

#include "utility_tls13.h"
#include "utility_mlkem768.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_TLS_GROUP_X25519          0x001DU
#define UTILITY_TLS_GROUP_X25519MLKEM768  0x11ECU

/* Telemetry from the most recent completed/attempted handshake (for test & CLI inspection) */
uint16_t utility_tls13_hybrid_last_group(void);
uint16_t utility_tls13_hybrid_last_cipher(void);
int      utility_tls13_hybrid_last_hrr(void);

/*
 * Test/audit seam: serialize a TLS 1.3 Hybrid ClientHello handshake message.
 * offer_group: 0 = dual offer (0x11EC + 0x001D), 0x11EC = hybrid only, 0x001D = classical only.
 * Returns total handshake message length in bytes, or 0 on buffer overflow.
 */
size_t utility_tls13_hybrid_format_client_hello(
    unsigned char *out,
    size_t cap,
    const char *sni_host,
    const unsigned char client_random[32],
    const unsigned char session_id[32],
    const unsigned char mlkem_ek[UTILITY_MLKEM768_EK_BYTES],
    const unsigned char x25519_pub[32],
    uint16_t offer_group,
    const unsigned char *cookie,
    size_t cookie_len
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_TLS13_HYBRID_H */
