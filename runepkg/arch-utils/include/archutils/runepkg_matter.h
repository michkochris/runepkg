/******************************************************************************
- Filename:    runepkg_matter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Shared Layer-0 C89 contracts: status codes, narrow stream interface, and normalized entry descriptors for runepkg and arch-utils
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef RUNEPKG_MATTER_H
#define RUNEPKG_MATTER_H

#include "runepkg_portable.h"
#include <stddef.h>
#include <sys/types.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define RUNEPKG_MAX_SYMLINK_DEPTH 40
#define RUNEPKG_RAW_CHUNK_SIZE    16384

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Unified status codes shared across all runepkg_*matter modules and libarchutils.
 * Strict C89: no trailing comma on final enumerator.
 */
typedef enum {
    RUNEPKG_MATTER_OK              =   0,
    RUNEPKG_MATTER_ERR_INVAL       =  -1,
    RUNEPKG_MATTER_ERR_NOMEM       =  -2,
    RUNEPKG_MATTER_ERR_IO          =  -3,
    RUNEPKG_MATTER_ERR_NOTFOUND    =  -4,
    RUNEPKG_MATTER_ERR_EXISTS      =  -5,
    RUNEPKG_MATTER_ERR_PERM        =  -6,
    RUNEPKG_MATTER_ERR_BOUNDARY    =  -7,
    RUNEPKG_MATTER_ERR_SYMLOOP     =  -8,
    RUNEPKG_MATTER_ERR_LIMIT       =  -9,
    RUNEPKG_MATTER_ERR_FORMAT      = -10,
    RUNEPKG_MATTER_ERR_UNSUPPORTED = -11,
    RUNEPKG_MATTER_ERR_CORRUPT     = -12,
    RUNEPKG_MATTER_ERR_NOTDIR      = -13,
    RUNEPKG_MATTER_ERR_ISDIR       = -14,
    RUNEPKG_MATTER_ERR_NOTEMPTY    = -15,
    RUNEPKG_MATTER_ERR_OVERFLOW    = -16
} runepkg_matter_status_t;

/*
 * Magic-byte detected container / stream / binary formats.
 */
typedef enum {
    RUNEPKG_FMT_UNKNOWN   = 0,
    RUNEPKG_FMT_AR        = 1,
    RUNEPKG_FMT_TAR_USTAR = 2,
    RUNEPKG_FMT_TAR_GNU   = 3,
    RUNEPKG_FMT_TAR_PAX   = 4,
    RUNEPKG_FMT_GZIP      = 5,
    RUNEPKG_FMT_XZ        = 6,
    RUNEPKG_FMT_ZSTD      = 7,
    RUNEPKG_FMT_ELF       = 8,
    RUNEPKG_FMT_RAW       = 9
} runepkg_format_t;

/*
 * Normalized archive / filesystem entry types.
 */
typedef enum {
    RUNEPKG_ENTRY_REG      = 0,
    RUNEPKG_ENTRY_DIR      = 1,
    RUNEPKG_ENTRY_SYMLINK  = 2,
    RUNEPKG_ENTRY_HARDLINK = 3,
    RUNEPKG_ENTRY_CHR      = 4,
    RUNEPKG_ENTRY_BLK      = 5,
    RUNEPKG_ENTRY_FIFO     = 6
} runepkg_entry_type_t;

/*
 * Normalized entry descriptor passed from archive parsers (darkmatter/submatter/oddmatter)
 * to filesystem & metadata engines (neomatter/mirrormatter/spinmatter).
 */
typedef struct {
    char                 path[PATH_MAX];
    char                 linkname[PATH_MAX];
    runepkg_entry_type_t type;
    mode_t               mode;
    uid_t                uid;
    gid_t                gid;
    uint64_t             size;
    long                 mtime_sec;
    long                 mtime_nsec;
    unsigned int         dev_major;
    unsigned int         dev_minor;
    int                  has_md5;
    unsigned char        md5[16];
    int                  has_sha256;
    unsigned char        sha256[32];
} runepkg_entry_t;

/*
 * Narrow reentrant I/O stream vtable (Structural Boundary #2).
 * Decouples rawmatter, fluxmatter, darkmatter, submatter, and oddmatter.
 */
typedef struct runepkg_stream runepkg_stream_t;

typedef ssize_t (*runepkg_stream_read_fn)(void *ctx, void *buf, size_t len);
typedef ssize_t (*runepkg_stream_write_fn)(void *ctx, const void *buf, size_t len);
typedef int     (*runepkg_stream_close_fn)(void *ctx);

struct runepkg_stream {
    runepkg_stream_read_fn  read_fn;
    runepkg_stream_write_fn write_fn;
    runepkg_stream_close_fn close_fn;
    void                   *ctx;
    uint64_t                bytes_read;
    uint64_t                bytes_written;
    uint64_t                max_bytes; /* 0 = unlimited */
    int                     last_errno;
};

/*
 * Optional journal / progress callback used by voidmatter / neomatter
 * so core modules never depend on global logging or runepkg_config.
 */
typedef void (*runepkg_matter_journal_fn)(void *ctx, const char *action, const char *path);

const char *runepkg_matter_strerror(runepkg_matter_status_t status);
runepkg_matter_status_t runepkg_matter_errno_to_status(int err_num);

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_MATTER_H */
