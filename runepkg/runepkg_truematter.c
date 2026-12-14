/******************************************************************************
- Filename:    runepkg_truematter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 magic-byte detection, lexical/physical path canonicalization, symlink-loop-safe readlink, and sysroot jail enforcement
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "runepkg_truematter.h"

const char *runepkg_matter_strerror(runepkg_matter_status_t status) {
    switch (status) {
        case RUNEPKG_MATTER_OK:              return "ok";
        case RUNEPKG_MATTER_ERR_INVAL:       return "invalid argument";
        case RUNEPKG_MATTER_ERR_NOMEM:       return "out of memory";
        case RUNEPKG_MATTER_ERR_IO:          return "i/o error";
        case RUNEPKG_MATTER_ERR_NOTFOUND:    return "no such file or directory";
        case RUNEPKG_MATTER_ERR_EXISTS:      return "file exists";
        case RUNEPKG_MATTER_ERR_PERM:        return "permission denied";
        case RUNEPKG_MATTER_ERR_BOUNDARY:    return "sysroot jail boundary violation";
        case RUNEPKG_MATTER_ERR_SYMLOOP:     return "too many levels of symbolic links";
        case RUNEPKG_MATTER_ERR_LIMIT:       return "stream or extraction size limit exceeded";
        case RUNEPKG_MATTER_ERR_FORMAT:      return "unrecognized or malformed format";
        case RUNEPKG_MATTER_ERR_UNSUPPORTED: return "unsupported operation or codec";
        case RUNEPKG_MATTER_ERR_CORRUPT:     return "corrupt archive or checksum mismatch";
        case RUNEPKG_MATTER_ERR_NOTDIR:      return "not a directory";
        case RUNEPKG_MATTER_ERR_ISDIR:       return "is a directory";
        case RUNEPKG_MATTER_ERR_NOTEMPTY:    return "directory not empty";
        case RUNEPKG_MATTER_ERR_OVERFLOW:    return "path or integer overflow";
        default:                             return "unknown error";
    }
}

runepkg_matter_status_t runepkg_matter_errno_to_status(int err_num) {
    switch (err_num) {
        case 0:         return RUNEPKG_MATTER_OK;
        case EINVAL:    return RUNEPKG_MATTER_ERR_INVAL;
        case ENOMEM:    return RUNEPKG_MATTER_ERR_NOMEM;
        case ENOENT:    return RUNEPKG_MATTER_ERR_NOTFOUND;
        case EEXIST:    return RUNEPKG_MATTER_ERR_EXISTS;
        case EACCES:
        case EPERM:
        case EROFS:     return RUNEPKG_MATTER_ERR_PERM;
        case ELOOP:     return RUNEPKG_MATTER_ERR_SYMLOOP;
        case ENOTDIR:   return RUNEPKG_MATTER_ERR_NOTDIR;
        case EISDIR:    return RUNEPKG_MATTER_ERR_ISDIR;
        case ENOTEMPTY: return RUNEPKG_MATTER_ERR_NOTEMPTY;
        case ENAMETOOLONG:
        case EOVERFLOW: return RUNEPKG_MATTER_ERR_OVERFLOW;
        default:        return RUNEPKG_MATTER_ERR_IO;
    }
}

runepkg_format_t runepkg_truematter_detect_magic(const unsigned char *buf, size_t len) {
    if (!buf || len == 0) {
        return RUNEPKG_FMT_UNKNOWN;
    }

    /* ar archive: "!<arch>\n" (8 bytes) */
    if (len >= 8 &&
        buf[0] == '!' && buf[1] == '<' && buf[2] == 'a' && buf[3] == 'r' &&
        buf[4] == 'c' && buf[5] == 'h' && buf[6] == '>' && buf[7] == '\n') {
        return RUNEPKG_FMT_AR;
    }

    /* ELF binary: 0x7f 'E' 'L' 'F' */
    if (len >= 4 && buf[0] == 0x7f && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F') {
        return RUNEPKG_FMT_ELF;
    }

    /* XZ stream: 0xFD '7' 'z' 'X' 'Z' 0x00 */
    if (len >= 6 &&
        buf[0] == 0xFD && buf[1] == 0x37 && buf[2] == 0x7A &&
        buf[3] == 0x58 && buf[4] == 0x5A && buf[5] == 0x00) {
        return RUNEPKG_FMT_XZ;
    }

    /* ZSTD frame: 0x28 0xB5 0x2F 0xFD */
    if (len >= 4 &&
        buf[0] == 0x28 && buf[1] == 0xB5 && buf[2] == 0x2F && buf[3] == 0xFD) {
        return RUNEPKG_FMT_ZSTD;
    }

    /* GZIP stream: 0x1F 0x8B */
    if (len >= 2 && buf[0] == 0x1F && buf[1] == 0x8B) {
        return RUNEPKG_FMT_GZIP;
    }

    /* TAR header magic at byte offset 257 (requires >= 265 bytes) */
    if (len >= 265) {
        if (memcmp(buf + 257, "ustar\0", 6) == 0) {
            if (len >= 157 && (buf[156] == 'x' || buf[156] == 'g')) {
                return RUNEPKG_FMT_TAR_PAX;
            }
            return RUNEPKG_FMT_TAR_USTAR;
        }
        if (memcmp(buf + 257, "ustar  \0", 8) == 0) {
            return RUNEPKG_FMT_TAR_GNU;
        }
    }

    return RUNEPKG_FMT_UNKNOWN;
}

const char *runepkg_truematter_format_name(runepkg_format_t fmt) {
    switch (fmt) {
        case RUNEPKG_FMT_AR:        return "ar";
        case RUNEPKG_FMT_TAR_USTAR: return "tar-ustar";
        case RUNEPKG_FMT_TAR_GNU:   return "tar-gnu";
        case RUNEPKG_FMT_TAR_PAX:   return "tar-pax";
        case RUNEPKG_FMT_GZIP:      return "gzip";
        case RUNEPKG_FMT_XZ:        return "xz";
        case RUNEPKG_FMT_ZSTD:      return "zstd";
        case RUNEPKG_FMT_ELF:       return "elf";
        case RUNEPKG_FMT_RAW:       return "raw";
        default:                    return "unknown";
    }
}

static int tm_path_has_prefix(const char *path, const char *prefix, size_t prefix_len) {
    if (!path || !prefix || prefix_len == 0) {
        return 0;
    }
    if (prefix_len == 1 && prefix[0] == '/') {
        return (path[0] == '/');
    }
    if (strncmp(path, prefix, prefix_len) != 0) {
        return 0;
    }
    return (path[prefix_len] == '\0' || path[prefix_len] == '/');
}

runepkg_matter_status_t runepkg_truematter_normalize_lexical(
    const char *path,
    int         allow_escape_root,
    char       *out_buf,
    size_t      out_sz
) {
    const char *p;
    const char *seg_start;
    size_t seg_len;
    int is_abs;
    size_t seg_offsets[512];
    size_t seg_lens[512];
    size_t depth;
    size_t pos;
    size_t i;

    if (!path || path[0] == '\0' || !out_buf || out_sz < 2) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    is_abs = (path[0] == '/');
    depth = 0;
    p = path;

    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        seg_start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        seg_len = (size_t)(p - seg_start);

        if (seg_len == 1 && seg_start[0] == '.') {
            continue;
        }
        if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.') {
            if (depth > 0) {
                /* Pop previous segment unless it is itself ".." */
                if (!(seg_lens[depth - 1] == 2 &&
                      path[seg_offsets[depth - 1]] == '.' &&
                      path[seg_offsets[depth - 1] + 1] == '.')) {
                    depth--;
                    continue;
                }
            }
            if (!allow_escape_root) {
                return RUNEPKG_MATTER_ERR_BOUNDARY;
            }
            if (is_abs) {
                /* POSIX: /.. == / when escape allowed */
                continue;
            }
            if (depth >= 512) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            seg_offsets[depth] = (size_t)(seg_start - path);
            seg_lens[depth] = seg_len;
            depth++;
            continue;
        }

        if (depth >= 512) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        seg_offsets[depth] = (size_t)(seg_start - path);
        seg_lens[depth] = seg_len;
        depth++;
    }

    pos = 0;
    if (is_abs) {
        out_buf[pos++] = '/';
    }

    for (i = 0; i < depth; i++) {
        if (i > 0) {
            if (pos + 1 >= out_sz) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            out_buf[pos++] = '/';
        }
        if (pos + seg_lens[i] >= out_sz) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memcpy(out_buf + pos, path + seg_offsets[i], seg_lens[i]);
        pos += seg_lens[i];
    }

    if (pos == 0) {
        out_buf[pos++] = is_abs ? '/' : '.';
    }
    out_buf[pos] = '\0';
    return RUNEPKG_MATTER_OK;
}

static runepkg_matter_status_t tm_join_and_normalize(
    const char *base_dir,
    const char *rel_or_abs,
    int         allow_escape_root,
    char       *out_buf,
    size_t      out_sz
) {
    char combined[PATH_MAX];
    int n;

    if (!rel_or_abs || rel_or_abs[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }
    if (rel_or_abs[0] == '/') {
        return runepkg_truematter_normalize_lexical(rel_or_abs, allow_escape_root, out_buf, out_sz);
    }
    if (!base_dir || base_dir[0] == '\0') {
        return runepkg_truematter_normalize_lexical(rel_or_abs, allow_escape_root, out_buf, out_sz);
    }
    if (strcmp(base_dir, "/") == 0) {
        n = snprintf(combined, sizeof(combined), "/%s", rel_or_abs);
    } else {
        n = snprintf(combined, sizeof(combined), "%s/%s", base_dir, rel_or_abs);
    }
    if (n < 0 || (size_t)n >= sizeof(combined)) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    return runepkg_truematter_normalize_lexical(combined, allow_escape_root, out_buf, out_sz);
}

static void tm_dirname(const char *path, char *out_dir, size_t out_sz) {
    const char *slash;
    size_t len;

    if (!path || !out_dir || out_sz < 2) {
        return;
    }
    slash = strrchr(path, '/');
    if (!slash) {
        out_dir[0] = '.';
        out_dir[1] = '\0';
        return;
    }
    if (slash == path) {
        out_dir[0] = '/';
        out_dir[1] = '\0';
        return;
    }
    len = (size_t)(slash - path);
    if (len >= out_sz) {
        len = out_sz - 1;
    }
    memcpy(out_dir, path, len);
    out_dir[len] = '\0';
}

runepkg_matter_status_t runepkg_truematter_assert_jail(
    const char *allowed_root,
    const char *candidate_path,
    const char *symlink_target,
    char       *out_resolved,
    size_t      out_sz
) {
    char norm_root[PATH_MAX];
    char norm_cand[PATH_MAX];
    char parent_dir[PATH_MAX];
    char target_resolved[PATH_MAX];
    char rel_in_root[PATH_MAX];
    size_t root_len;
    runepkg_matter_status_t st;

    if (!candidate_path || candidate_path[0] == '\0') {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (!allowed_root || allowed_root[0] == '\0') {
        allowed_root = "/";
    }

    st = runepkg_truematter_normalize_lexical(allowed_root, 1, norm_root, sizeof(norm_root));
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }
    root_len = strlen(norm_root);

    /* Normalize candidate path: if relative, anchor inside norm_root */
    if (candidate_path[0] == '/') {
        st = runepkg_truematter_normalize_lexical(candidate_path, 0, norm_cand, sizeof(norm_cand));
    } else {
        st = runepkg_truematter_normalize_lexical(candidate_path, 0, rel_in_root, sizeof(rel_in_root));
        if (st == RUNEPKG_MATTER_OK) {
            st = tm_join_and_normalize(norm_root, rel_in_root, 0, norm_cand, sizeof(norm_cand));
        }
    }
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    if (!tm_path_has_prefix(norm_cand, norm_root, root_len)) {
        return RUNEPKG_MATTER_ERR_BOUNDARY;
    }

    if (symlink_target && symlink_target[0] != '\0') {
        if (symlink_target[0] == '/') {
            /*
             * Absolute symlink target inside a sysroot: either already prefixed
             * by norm_root, or treat as sysroot-relative only if root is "/".
             */
            st = runepkg_truematter_normalize_lexical(symlink_target, 0, target_resolved, sizeof(target_resolved));
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            if (!tm_path_has_prefix(target_resolved, norm_root, root_len)) {
                return RUNEPKG_MATTER_ERR_BOUNDARY;
            }
        } else {
            /*
             * Relative symlink target: resolve against parent directory of candidate_path
             * (strictly disallowing traversal above norm_root).
             */
            tm_dirname(norm_cand, parent_dir, sizeof(parent_dir));
            st = tm_join_and_normalize(parent_dir, symlink_target, 0, target_resolved, sizeof(target_resolved));
            if (st != RUNEPKG_MATTER_OK) {
                return st;
            }
            if (!tm_path_has_prefix(target_resolved, norm_root, root_len)) {
                return RUNEPKG_MATTER_ERR_BOUNDARY;
            }
        }
    }

    if (out_resolved && out_sz > 0) {
        size_t clen = strlen(norm_cand);
        if (clen >= out_sz) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memcpy(out_resolved, norm_cand, clen + 1);
    }

    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_truematter_readlink(
    const char *path,
    char       *out_buf,
    size_t      out_sz
) {
    ssize_t n;

    if (!path || path[0] == '\0' || !out_buf || out_sz < 2) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    n = readlink(path, out_buf, out_sz - 1);
    if (n < 0) {
        return runepkg_matter_errno_to_status(errno);
    }
    if ((size_t)n >= out_sz - 1) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    out_buf[n] = '\0';
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_truematter_readlink_f(
    const char *sysroot,
    const char *path,
    char       *out_buf,
    size_t      out_sz
) {
    char norm_root[PATH_MAX];
    char work_remaining[PATH_MAX];
    char resolved[PATH_MAX];
    char link_target[PATH_MAX];
    char next_remaining[PATH_MAX];
    char cwd_buf[PATH_MAX];
    struct stat st;
    int symlinks_followed;
    int has_jail;
    size_t root_len;
    runepkg_matter_status_t mstat;

    if (!path || path[0] == '\0' || !out_buf || out_sz < 2) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    has_jail = (sysroot && sysroot[0] != '\0' && strcmp(sysroot, "/") != 0);
    if (has_jail) {
        mstat = runepkg_truematter_normalize_lexical(sysroot, 1, norm_root, sizeof(norm_root));
        if (mstat != RUNEPKG_MATTER_OK) {
            return mstat;
        }
        root_len = strlen(norm_root);
    } else {
        norm_root[0] = '/';
        norm_root[1] = '\0';
        root_len = 1;
    }

    /* Seed initial starting path */
    if (path[0] == '/') {
        if (strlen(path) >= sizeof(work_remaining)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        strcpy(work_remaining, path);
        resolved[0] = '/';
        resolved[1] = '\0';
    } else {
        if (!getcwd(cwd_buf, sizeof(cwd_buf))) {
            return runepkg_matter_errno_to_status(errno);
        }
        if (snprintf(work_remaining, sizeof(work_remaining), "%s/%s", cwd_buf, path) >= (int)sizeof(work_remaining)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        resolved[0] = '/';
        resolved[1] = '\0';
    }

    symlinks_followed = 0;

    while (work_remaining[0] != '\0') {
        const char *p = work_remaining;
        const char *seg_start;
        size_t seg_len;
        char candidate[PATH_MAX];
        size_t res_len;

        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        seg_start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        seg_len = (size_t)(p - seg_start);

        /* Advance work_remaining to the rest after this segment */
        if (*p == '/') {
            while (*p == '/') {
                p++;
            }
        }
        if (strlen(p) >= sizeof(next_remaining)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        strcpy(next_remaining, p);

        if (seg_len == 1 && seg_start[0] == '.') {
            strcpy(work_remaining, next_remaining);
            continue;
        }
        if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.') {
            char parent[PATH_MAX];
            tm_dirname(resolved, parent, sizeof(parent));
            if (has_jail && !tm_path_has_prefix(parent, norm_root, root_len) &&
                tm_path_has_prefix(resolved, norm_root, root_len)) {
                return RUNEPKG_MATTER_ERR_BOUNDARY;
            }
            strcpy(resolved, parent);
            strcpy(work_remaining, next_remaining);
            continue;
        }

        res_len = strlen(resolved);
        if (res_len == 1 && resolved[0] == '/') {
            if (1 + seg_len >= sizeof(candidate)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            candidate[0] = '/';
            memcpy(candidate + 1, seg_start, seg_len);
            candidate[1 + seg_len] = '\0';
        } else {
            if (res_len + 1 + seg_len >= sizeof(candidate)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(candidate, resolved, res_len);
            candidate[res_len] = '/';
            memcpy(candidate + res_len + 1, seg_start, seg_len);
            candidate[res_len + 1 + seg_len] = '\0';
        }

        if (lstat(candidate, &st) == 0 && S_ISLNK(st.st_mode)) {
            ssize_t ln_len;
            symlinks_followed++;
            if (symlinks_followed > RUNEPKG_MAX_SYMLINK_DEPTH) {
                return RUNEPKG_MATTER_ERR_SYMLOOP;
            }
            ln_len = readlink(candidate, link_target, sizeof(link_target) - 1);
            if (ln_len < 0) {
                return runepkg_matter_errno_to_status(errno);
            }
            link_target[ln_len] = '\0';

            if (link_target[0] == '/') {
                if (has_jail) {
                    /* Resolve absolute link inside sysroot jail */
                    if (tm_path_has_prefix(link_target, norm_root, root_len)) {
                        resolved[0] = '/';
                        resolved[1] = '\0';
                        if (next_remaining[0] != '\0') {
                            if (snprintf(work_remaining, sizeof(work_remaining), "%s/%s", link_target, next_remaining) >= (int)sizeof(work_remaining)) {
                                return RUNEPKG_MATTER_ERR_OVERFLOW;
                            }
                        } else {
                            strcpy(work_remaining, link_target);
                        }
                    } else {
                        /* Symlink points to absolute path outside sysroot jail */
                        return RUNEPKG_MATTER_ERR_BOUNDARY;
                    }
                } else {
                    resolved[0] = '/';
                    resolved[1] = '\0';
                    if (next_remaining[0] != '\0') {
                        if (snprintf(work_remaining, sizeof(work_remaining), "%s/%s", link_target, next_remaining) >= (int)sizeof(work_remaining)) {
                            return RUNEPKG_MATTER_ERR_OVERFLOW;
                        }
                    } else {
                        strcpy(work_remaining, link_target);
                    }
                }
            } else {
                /* Relative symlink: keep resolved as parent dir, prepend link_target */
                if (next_remaining[0] != '\0') {
                    if (snprintf(work_remaining, sizeof(work_remaining), "%s/%s", link_target, next_remaining) >= (int)sizeof(work_remaining)) {
                        return RUNEPKG_MATTER_ERR_OVERFLOW;
                    }
                } else {
                    strcpy(work_remaining, link_target);
                }
            }
            continue;
        }

        /* Regular component (or non-existent final component like GNU readlink -f) */
        strcpy(resolved, candidate);
        strcpy(work_remaining, next_remaining);
    }

    if (has_jail && !tm_path_has_prefix(resolved, norm_root, root_len)) {
        return RUNEPKG_MATTER_ERR_BOUNDARY;
    }

    if (strlen(resolved) >= out_sz) {
        return RUNEPKG_MATTER_ERR_OVERFLOW;
    }
    strcpy(out_buf, resolved);
    return RUNEPKG_MATTER_OK;
}

/* ============================================================================
 * ELF Parsing
 * ========================================================================== */

#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string.h>

runepkg_matter_status_t runepkg_truematter_elf_get_needed(
    const char *elf_path,
    runepkg_truematter_elf_needed_cb cb,
    void *user_ctx
) {
    int fd;
    struct stat st;
    void *map = MAP_FAILED;
    unsigned char *ptr;
    runepkg_matter_status_t rc = RUNEPKG_MATTER_OK;
    int is_64 = 0;
    int is_lsb = 1;
    uint64_t phoff = 0;
    uint16_t phnum = 0;
    uint16_t phentsize = 0;
    uint64_t dynamic_offset = 0;
    uint64_t dynamic_size = 0;
    uint64_t strtab_offset = 0;
    int i;

    if (!elf_path || !cb) return RUNEPKG_MATTER_ERR_INVAL;

    fd = open(elf_path, O_RDONLY);
    if (fd < 0) return runepkg_matter_errno_to_status(errno);

    if (fstat(fd, &st) < 0 || st.st_size < 64) {
        rc = RUNEPKG_MATTER_ERR_CORRUPT;
        goto out;
    }

    map = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        rc = runepkg_matter_errno_to_status(errno);
        goto out;
    }

    ptr = (unsigned char *)map;
    if (ptr[0] != 0x7f || ptr[1] != 'E' || ptr[2] != 'L' || ptr[3] != 'F') {
        rc = RUNEPKG_MATTER_ERR_CORRUPT;
        goto out;
    }

    is_64 = (ptr[EI_CLASS] == ELFCLASS64);
    is_lsb = (ptr[EI_DATA] == ELFDATA2LSB);
    (void)is_lsb;

    if (is_64) {
        Elf64_Ehdr *ehdr = (Elf64_Ehdr *)ptr;
        phoff = ehdr->e_phoff;
        phnum = ehdr->e_phnum;
        phentsize = ehdr->e_phentsize;
    } else {
        Elf32_Ehdr *ehdr = (Elf32_Ehdr *)ptr;
        phoff = ehdr->e_phoff;
        phnum = ehdr->e_phnum;
        phentsize = ehdr->e_phentsize;
    }

    if (phoff == 0 || phoff + (phnum * phentsize) > (uint64_t)st.st_size) {
        rc = RUNEPKG_MATTER_ERR_CORRUPT;
        goto out;
    }

    for (i = 0; i < phnum; i++) {
        uint32_t p_type;
        uint64_t p_offset;
        uint64_t p_filesz;

        if (is_64) {
            Elf64_Phdr *phdr = (Elf64_Phdr *)(ptr + phoff + (i * phentsize));
            p_type = phdr->p_type;
            p_offset = phdr->p_offset;
            p_filesz = phdr->p_filesz;
        } else {
            Elf32_Phdr *phdr = (Elf32_Phdr *)(ptr + phoff + (i * phentsize));
            p_type = phdr->p_type;
            p_offset = phdr->p_offset;
            p_filesz = phdr->p_filesz;
        }

        if (p_type == PT_DYNAMIC) {
            dynamic_offset = p_offset;
            dynamic_size = p_filesz;
            break;
        }
    }

    if (dynamic_offset == 0) {
        goto out;
    }

    if (dynamic_offset + dynamic_size > (uint64_t)st.st_size) {
        rc = RUNEPKG_MATTER_ERR_CORRUPT;
        goto out;
    }

    for (i = 0; ; i++) {
        uint64_t d_tag;
        uint64_t d_val;
        uint64_t dyn_elem_off;

        if (is_64) {
            Elf64_Dyn *dyn;
            dyn_elem_off = dynamic_offset + (i * sizeof(Elf64_Dyn));
            if (dyn_elem_off + sizeof(Elf64_Dyn) > (uint64_t)st.st_size) break;
            dyn = (Elf64_Dyn *)(ptr + dyn_elem_off);
            d_tag = dyn->d_tag;
            d_val = dyn->d_un.d_val;
        } else {
            Elf32_Dyn *dyn;
            dyn_elem_off = dynamic_offset + (i * sizeof(Elf32_Dyn));
            if (dyn_elem_off + sizeof(Elf32_Dyn) > (uint64_t)st.st_size) break;
            dyn = (Elf32_Dyn *)(ptr + dyn_elem_off);
            d_tag = dyn->d_tag;
            d_val = dyn->d_un.d_val;
        }

        if (d_tag == DT_NULL) break;
        if (d_tag == DT_STRTAB) {
            int j;
            strtab_offset = 0;
            for (j = 0; j < phnum; j++) {
                uint32_t pt;
                uint64_t pv, po, ps;
                if (is_64) {
                    Elf64_Phdr *phdr = (Elf64_Phdr *)(ptr + phoff + (j * phentsize));
                    pt = phdr->p_type; pv = phdr->p_vaddr; po = phdr->p_offset; ps = phdr->p_memsz;
                } else {
                    Elf32_Phdr *phdr = (Elf32_Phdr *)(ptr + phoff + (j * phentsize));
                    pt = phdr->p_type; pv = phdr->p_vaddr; po = phdr->p_offset; ps = phdr->p_memsz;
                }
                if (pt == PT_LOAD && d_val >= pv && d_val < pv + ps) {
                    strtab_offset = po + (d_val - pv);
                    break;
                }
            }
            break;
        }
    }

    if (strtab_offset == 0 || strtab_offset >= (uint64_t)st.st_size) {
        goto out;
    }

    for (i = 0; ; i++) {
        uint64_t d_tag;
        uint64_t d_val;
        uint64_t dyn_elem_off;

        if (is_64) {
            Elf64_Dyn *dyn;
            dyn_elem_off = dynamic_offset + (i * sizeof(Elf64_Dyn));
            if (dyn_elem_off + sizeof(Elf64_Dyn) > (uint64_t)st.st_size) break;
            dyn = (Elf64_Dyn *)(ptr + dyn_elem_off);
            d_tag = dyn->d_tag;
            d_val = dyn->d_un.d_val;
        } else {
            Elf32_Dyn *dyn;
            dyn_elem_off = dynamic_offset + (i * sizeof(Elf32_Dyn));
            if (dyn_elem_off + sizeof(Elf32_Dyn) > (uint64_t)st.st_size) break;
            dyn = (Elf32_Dyn *)(ptr + dyn_elem_off);
            d_tag = dyn->d_tag;
            d_val = dyn->d_un.d_val;
        }

        if (d_tag == DT_NULL) break;
        if (d_tag == DT_NEEDED) {
            uint64_t name_off = strtab_offset + d_val;
            if (name_off < (uint64_t)st.st_size) {
                const char *libname = (const char *)(ptr + name_off);
                size_t max_len = st.st_size - name_off;
                if (strnlen(libname, max_len) < max_len) {
                    rc = cb(libname, user_ctx);
                    if (rc != RUNEPKG_MATTER_OK) break;
                }
            }
        }
    }

out:
    if (map != MAP_FAILED) munmap(map, st.st_size);
    if (fd >= 0) close(fd);
    return rc;
}
