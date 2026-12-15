/******************************************************************************
- Filename:    utility_matter.h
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

#ifndef UTILITY_MATTER_H
#define UTILITY_MATTER_H

#include "utility_portable.h"
#include <stddef.h>
#include <sys/types.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define UTILITY_MAX_SYMLINK_DEPTH 40
#define UTILITY_RAW_CHUNK_SIZE    16384

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Unified status codes shared across all utility_*matter modules and libarchutils.
 * Strict C89: no trailing comma on final enumerator.
 */
typedef enum {
    UTILITY_MATTER_OK              =   0,
    UTILITY_MATTER_ERR_INVAL       =  -1,
    UTILITY_MATTER_ERR_NOMEM       =  -2,
    UTILITY_MATTER_ERR_IO          =  -3,
    UTILITY_MATTER_ERR_NOTFOUND    =  -4,
    UTILITY_MATTER_ERR_EXISTS      =  -5,
    UTILITY_MATTER_ERR_PERM        =  -6,
    UTILITY_MATTER_ERR_BOUNDARY    =  -7,
    UTILITY_MATTER_ERR_SYMLOOP     =  -8,
    UTILITY_MATTER_ERR_LIMIT       =  -9,
    UTILITY_MATTER_ERR_FORMAT      = -10,
    UTILITY_MATTER_ERR_UNSUPPORTED = -11,
    UTILITY_MATTER_ERR_CORRUPT     = -12,
    UTILITY_MATTER_ERR_NOTDIR      = -13,
    UTILITY_MATTER_ERR_ISDIR       = -14,
    UTILITY_MATTER_ERR_NOTEMPTY    = -15,
    UTILITY_MATTER_ERR_OVERFLOW    = -16
} utility_matter_status_t;

typedef utility_matter_status_t runepkg_matter_status_t;
#define RUNEPKG_MATTER_OK UTILITY_MATTER_OK

typedef enum {
    UTILITY_MODE_HOST   = 0,
    UTILITY_MODE_TARGET = 1,
    RUNEPKG_MODE_HOST   = 0,
    RUNEPKG_MODE_TARGET = 1
} utility_exec_mode_t;

typedef utility_exec_mode_t runepkg_exec_mode_t;

/*
 * Magic-byte detected container / stream / binary formats.
 */
typedef enum {
    UTILITY_FMT_UNKNOWN   = 0,
    UTILITY_FMT_AR        = 1,
    UTILITY_FMT_TAR_USTAR = 2,
    UTILITY_FMT_TAR_GNU   = 3,
    UTILITY_FMT_TAR_PAX   = 4,
    UTILITY_FMT_GZIP      = 5,
    UTILITY_FMT_XZ        = 6,
    UTILITY_FMT_ZSTD      = 7,
    UTILITY_FMT_ELF       = 8,
    UTILITY_FMT_RAW       = 9
} utility_format_t;

/*
 * Normalized archive / filesystem entry types.
 */
typedef enum {
    UTILITY_ENTRY_REG      = 0,
    UTILITY_ENTRY_DIR      = 1,
    UTILITY_ENTRY_SYMLINK  = 2,
    UTILITY_ENTRY_HARDLINK = 3,
    UTILITY_ENTRY_CHR      = 4,
    UTILITY_ENTRY_BLK      = 5,
    UTILITY_ENTRY_FIFO     = 6
} utility_entry_type_t;

/*
 * Normalized entry descriptor passed from archive parsers (darkmatter/submatter/oddmatter)
 * to filesystem & metadata engines (neomatter/mirrormatter/spinmatter).
 */
typedef struct {
    char                 path[PATH_MAX];
    char                 linkname[PATH_MAX];
    utility_entry_type_t type;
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
} utility_entry_t;

/*
 * Narrow reentrant I/O stream vtable (Structural Boundary #2).
 * Decouples rawmatter, fluxmatter, darkmatter, submatter, and oddmatter.
 */
typedef struct utility_stream utility_stream_t;

typedef ssize_t (*utility_stream_read_fn)(void *ctx, void *buf, size_t len);
typedef ssize_t (*utility_stream_write_fn)(void *ctx, const void *buf, size_t len);
typedef int     (*utility_stream_close_fn)(void *ctx);

struct utility_stream {
    utility_stream_read_fn  read_fn;
    utility_stream_write_fn write_fn;
    utility_stream_close_fn close_fn;
    void                   *ctx;
    uint64_t                bytes_read;
    uint64_t                bytes_written;
    uint64_t                max_bytes; /* 0 = unlimited */
    int                     last_errno;
};

typedef utility_stream_t runepkg_stream_t;
typedef utility_entry_t runepkg_entry_t;
#define RUNEPKG_MATTER_OK UTILITY_MATTER_OK
#define RUNEPKG_ENTRY_REG UTILITY_ENTRY_REG
#define RUNEPKG_ENTRY_DIR UTILITY_ENTRY_DIR
#define RUNEPKG_ENTRY_SYMLINK UTILITY_ENTRY_SYMLINK
#define RUNEPKG_ENTRY_HARDLINK UTILITY_ENTRY_HARDLINK
#define RUNEPKG_ENTRY_CHR UTILITY_ENTRY_CHR
#define RUNEPKG_ENTRY_BLK UTILITY_ENTRY_BLK
#define RUNEPKG_ENTRY_FIFO UTILITY_ENTRY_FIFO

/*
 * Optional journal / progress callback used by voidmatter / neomatter
 * so core modules never depend on global logging or utility_config.
 */
typedef void (*utility_matter_journal_fn)(void *ctx, const char *action, const char *path);

const char *utility_matter_strerror(utility_matter_status_t status);
utility_matter_status_t utility_matter_errno_to_status(int err_num);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_MATTER_H */
