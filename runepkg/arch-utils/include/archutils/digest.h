/******************************************************************************
- Filename:    include/archutils/digest.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for clean-room MD5 and SHA-256 digests
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef ARCHUTILS_DIGEST_H
#define ARCHUTILS_DIGEST_H

#include "../../runepkg_digest.h"

#ifdef __cplusplus
extern "C" {
#endif

#define archutils_md5_file        runepkg_digest_file_md5
#define archutils_sha256_file     runepkg_digest_file_sha256
#define archutils_verify_manifest runepkg_digest_verify_manifest

#ifdef __cplusplus
}
#endif

#endif /* ARCHUTILS_DIGEST_H */
