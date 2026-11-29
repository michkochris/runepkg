/******************************************************************************
- Filename:    include/archutils/fs.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for jail-safe filesystem, link, metadata, and rootfs primitives
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef ARCHUTILS_FS_H
#define ARCHUTILS_FS_H

#include "../../runepkg_mirrormatter.h"
#include "../../runepkg_neomatter.h"
#include "../../runepkg_protomatter.h"
#include "../../runepkg_redmatter.h"
#include "../../runepkg_spinmatter.h"
#include "../../runepkg_truematter.h"
#include "../../runepkg_voidmatter.h"

#ifdef __cplusplus
extern "C" {
#endif

#define archutils_mkdir            runepkg_neomatter_mkdir
#define archutils_copy_tree        runepkg_neomatter_copy_tree
#define archutils_remove           runepkg_voidmatter_remove
#define archutils_link             runepkg_mirrormatter_link
#define archutils_chmod            runepkg_spinmatter_chmod
#define archutils_chown            runepkg_spinmatter_chown
#define archutils_touch            runepkg_spinmatter_touch
#define archutils_readlink_f       runepkg_truematter_readlink_f
#define archutils_bootstrap_rootfs runepkg_protomatter_bootstrap_rootfs

#ifdef __cplusplus
}
#endif

#endif /* ARCHUTILS_FS_H */
