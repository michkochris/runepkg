/******************************************************************************
- Filename:    include/archutils/archive.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for archive (ar/tar/.deb) and decompression streams
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef ARCHUTILS_ARCHIVE_H
#define ARCHUTILS_ARCHIVE_H

#include "../../runepkg_darkmatter.h"
#include "../../runepkg_exomatter.h"
#include "../../runepkg_fluxmatter.h"
#include "../../runepkg_oddmatter.h"
#include "../../runepkg_submatter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* High-level libarchutils aliases */
#define archutils_ar_extract      runepkg_darkmatter_extract_file
#define archutils_tar_extract_dir runepkg_submatter_extract_to_dir
#define archutils_deb_extract     runepkg_exomatter_extract_deb

#ifdef __cplusplus
}
#endif

#endif /* ARCHUTILS_ARCHIVE_H */
