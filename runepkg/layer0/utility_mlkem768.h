/******************************************************************************
- Filename:    utility_mlkem768.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-23
- Description: Layer 0 Pure ANSI C89 NIST FIPS 203 ML-KEM-768 Post-Quantum KEM
               (k=3, n=256, q=3329, eta1=2, eta2=2, du=10, dv=4)
               Zero external dependencies, zero heap allocations, constant-time
               implicit rejection (Algorithm 18) and input modulus checks.
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_MLKEM768_H
#define UTILITY_MLKEM768_H

#include "utility_portable.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_MLKEM768_EK_BYTES    1184U
#define UTILITY_MLKEM768_DK_BYTES    2400U
#define UTILITY_MLKEM768_CT_BYTES    1088U
#define UTILITY_MLKEM768_SS_BYTES    32U
#define UTILITY_MLKEM768_SEED_BYTES  32U

/*
 * NIST FIPS 203 Algorithm 16: ML-KEM.KeyGen_internal(d, z)
 * Deterministic key generation from 32-byte d and 32-byte z.
 * Returns 0 on success, -1 on invalid pointer.
 */
int utility_mlkem768_keygen_internal(
    unsigned char out_ek[UTILITY_MLKEM768_EK_BYTES],
    unsigned char out_dk[UTILITY_MLKEM768_DK_BYTES],
    const unsigned char d[UTILITY_MLKEM768_SEED_BYTES],
    const unsigned char z[UTILITY_MLKEM768_SEED_BYTES]
);

/*
 * NIST FIPS 203 Algorithm 19: ML-KEM.KeyGen()
 * Generates ML-KEM-768 encapsulation key (1184 B) and decapsulation key (2400 B)
 * using 64 bytes of CSPRNG randomness (d = rand64[0..31], z = rand64[32..63]).
 */
int utility_mlkem768_keygen(
    unsigned char out_ek[UTILITY_MLKEM768_EK_BYTES],
    unsigned char out_dk[UTILITY_MLKEM768_DK_BYTES],
    const unsigned char rand64[64]
);

/*
 * NIST FIPS 203 Algorithm 17: ML-KEM.Encaps_internal(ek, m)
 * Validates encapsulation key (every 12-bit coefficient < 3329 per FIPS 203 §7.2),
 * derives shared secret (32 B) and ciphertext (1088 B) deterministically from m.
 * Returns 0 on success, -1 if ek fails modulus validation or NULL args.
 */
int utility_mlkem768_encaps_internal(
    unsigned char out_ct[UTILITY_MLKEM768_CT_BYTES],
    unsigned char out_ss[UTILITY_MLKEM768_SS_BYTES],
    const unsigned char ek[UTILITY_MLKEM768_EK_BYTES],
    const unsigned char m[UTILITY_MLKEM768_SEED_BYTES]
);

/*
 * NIST FIPS 203 Algorithm 18 / 21: ML-KEM.Decaps(dk, ct)
 * Validates dk hash consistency (H(ek) == h) and ek modulus bounds, performs
 * Fujisaki-Okamoto re-encryption check, and selects K' vs implicit-rejection
 * J(z || ct) in constant time with zero secret-dependent branches.
 * Returns 0 on success, -1 only if dk itself is structurally invalid.
 */
int utility_mlkem768_decaps(
    unsigned char out_ss[UTILITY_MLKEM768_SS_BYTES],
    const unsigned char ct[UTILITY_MLKEM768_CT_BYTES],
    const unsigned char dk[UTILITY_MLKEM768_DK_BYTES]
);

/* Self-test helper: verify algebraic NTT round-trip & Compress_d bounds */
int utility_mlkem768_selftest_math(void);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_MLKEM768_H */
