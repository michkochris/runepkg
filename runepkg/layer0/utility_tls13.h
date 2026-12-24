/******************************************************************************
- Filename:    utility_tls13.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 pure ANSI C89 clean-room TLS 1.3 (RFC 8446) client
               driver implementing utility_tls_driver_t (X25519, HKDF-SHA256,
               ChaCha20-Poly1305, AES-128-GCM, zero external crypto libraries).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_TLS13_H
#define ARCH_UTILS_UTILITY_TLS13_H

#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Built-in pure C89 TLS 1.3 driver implementing utility_tls_driver_t */
extern const utility_tls_driver_t g_utility_tls13_driver;

/* Register g_utility_tls13_driver as the global Layer 0 default TLS driver. */
void utility_tls13_register_default(void);

/* --- Exposed Clean-Room Primitives (for test_layer0 RFC vector audits) --- */

/* RFC 2104 HMAC-SHA256 */
void utility_hmac_sha256(
    const unsigned char *key,
    size_t key_len,
    const unsigned char *data,
    size_t data_len,
    unsigned char out_mac[32]
);

/* RFC 5869 HKDF-Extract & HKDF-Expand (SHA-256) */
void utility_hkdf_extract(
    const unsigned char *salt,
    size_t salt_len,
    const unsigned char *ikm,
    size_t ikm_len,
    unsigned char out_prk[32]
);

utility_error_t utility_hkdf_expand(
    const unsigned char prk[32],
    const unsigned char *info,
    size_t info_len,
    unsigned char *out_okm,
    size_t out_len
);

/* RFC 8446 Section 7.1 HKDF-Expand-Label ("tls13 " + label) */
utility_error_t utility_hkdf_expand_label(
    const unsigned char secret[32],
    const char *label,
    const unsigned char *context,
    size_t context_len,
    unsigned char *out,
    size_t out_len
);

/* RFC 7748 X25519 scalar multiplication (constant-time) */
void utility_x25519(
    unsigned char out_shared[32],
    const unsigned char scalar[32],
    const unsigned char u_coord[32]
);

void utility_x25519_public_key(
    unsigned char out_pub[32],
    const unsigned char priv[32]
);

/* RFC 8439 ChaCha20-Poly1305 AEAD */
void utility_chacha20_poly1305_seal(
    const unsigned char key[32],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *pt,
    size_t pt_len,
    unsigned char *ct,
    unsigned char tag[16]
);

int utility_chacha20_poly1305_open(
    const unsigned char key[32],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    const unsigned char tag[16],
    unsigned char *pt
);

/* NIST SP 800-38D AES-128-GCM AEAD */
void utility_aes128_gcm_seal(
    const unsigned char key[16],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *pt,
    size_t pt_len,
    unsigned char *ct,
    unsigned char tag[16]
);

int utility_aes128_gcm_open(
    const unsigned char key[16],
    const unsigned char nonce[12],
    const unsigned char *aad,
    size_t aad_len,
    const unsigned char *ct,
    size_t ct_len,
    const unsigned char tag[16],
    unsigned char *pt
);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_TLS13_H */
