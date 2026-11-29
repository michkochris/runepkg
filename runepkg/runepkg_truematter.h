/******************************************************************************
- Filename:    runepkg_truematter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Magic-byte format detection, lexical/physical path canonicalization, symlink-loop-safe readlink, and sysroot jail enforcement
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_TRUEMATTER_H
#define RUNEPKG_TRUEMATTER_H

#include "runepkg_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Inspects leading magic bytes (up to 512 bytes for USTAR/GNU tar detection)
 * and classifies the archive, compression stream, or ELF format.
 */
runepkg_format_t runepkg_truematter_detect_magic(const unsigned char *buf, size_t len);
const char *runepkg_truematter_format_name(runepkg_format_t fmt);

/*
 * Lexically normalizes a path without touching the filesystem:
 * collapses duplicate slashes, removes '.' segments, resolves '..' segments.
 * If allow_escape_root == 0 and a relative path attempts to traverse above root
 * via leading '..', returns RUNEPKG_MATTER_ERR_BOUNDARY.
 */
runepkg_matter_status_t runepkg_truematter_normalize_lexical(
    const char *path,
    int         allow_escape_root,
    char       *out_buf,
    size_t      out_sz
);

/*
 * Verifies that candidate_path (and optional symlink_target) stay strictly
 * within allowed_root. Unlike naive strstr("..") checks, valid in-sysroot
 * relative symlink targets (such as "../lib/x86_64-linux-gnu/ld-linux.so.2")
 * are resolved against dirname(candidate_path) inside allowed_root and permitted
 * if and only if their normalized destination remains inside allowed_root.
 */
runepkg_matter_status_t runepkg_truematter_assert_jail(
    const char *allowed_root,
    const char *candidate_path,
    const char *symlink_target,
    char       *out_resolved,
    size_t      out_sz
);

/*
 * Direct POSIX readlink() wrapper (does not follow symlink chain).
 */
runepkg_matter_status_t runepkg_truematter_readlink(
    const char *path,
    char       *out_buf,
    size_t      out_sz
);

/*
 * Canonical readlink -f implementation with explicit symlink loop detection
 * (RUNEPKG_MAX_SYMLINK_DEPTH) and optional sysroot jail containment.
 * If sysroot is NULL or empty, resolves against host root "/".
 */
runepkg_matter_status_t runepkg_truematter_readlink_f(
    const char *sysroot,
    const char *path,
    char       *out_buf,
    size_t      out_sz
);

/*
 * Directly parse ELF PT_DYNAMIC / DT_NEEDED / DT_STRTAB to extract library dependencies.
 * The provided callback is invoked for each library name found.
 */
typedef runepkg_matter_status_t (*runepkg_truematter_elf_needed_cb)(const char *libname, void *user_ctx);
runepkg_matter_status_t runepkg_truematter_elf_get_needed(
    const char *elf_path,
    runepkg_truematter_elf_needed_cb cb,
    void *user_ctx
);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_TRUEMATTER_H */
