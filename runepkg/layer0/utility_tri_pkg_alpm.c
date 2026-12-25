/******************************************************************************
- Filename:    utility_tri_pkg_alpm.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 Priority 3 Arch Linux / ALPM Package Backend (Pure ANSI C89):
               - Authentic libalpm vercmp (epoch:pkgver-pkgrel, alpha < EOF)
               - Magic-byte auto-detected streaming .db TAR-desc indexer ->
                 pkginfo.bin + autocomplete.bin (binary-neutral LE stores)
               - .PKGINFO parser & strict dot-metadata quarantine (.PKGINFO,
                 .MTREE, .BUILDINFO, .INSTALL, .CHANGELOG never pollute root)
               - 4-Gate Zero-Disk-Touch Primitive Install (Live-Root Latch ->
                 Header/Arch -> SHA-256 -> In-Memory TAR Audit with ELF ArchGate
                 & 'any' ELF shield -> Jailed Commit -> FHS/ld -> Binary DB)
               - LIFO Manifest Uninstall (alpm_remove_primitive)
               - Forward-compatible HTTP/1.1-2-3 style extension seams
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg_internal.h"
#include "utility_stream.h"
#include "utility_digestion.h"
#include "utility_fluxmatter.h"
#include "utility_submatter.h"
#include "utility_rawmatter.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Optional Layer 2 pluggable extension seams (inert in deterministic Layer 0) */
static utility_alpm_hooks_t s_alpm_hooks;
static int s_alpm_hooks_active = 0;

void utility_tri_pkg_alpm_set_hooks(const utility_alpm_hooks_t *hooks) {
    if (!hooks) {
        memset(&s_alpm_hooks, 0, sizeof(s_alpm_hooks));
        s_alpm_hooks_active = 0;
        return;
    }
    s_alpm_hooks = *hooks;
    s_alpm_hooks_active = 1;
}

/* --- Small Bounds-Checked String Helpers (Zero Format-Overflow Warnings) --- */

static void alpm_copy_field(char *dst, size_t dst_sz, const char *src) {
    size_t len;
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        src++;
    }
    len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n')) {
        len--;
    }
    if (len >= dst_sz) {
        len = dst_sz - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int alpm_append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    size_t len;
    if (!dst || !pos || !src || *pos >= cap) {
        return -1;
    }
    len = strlen(src);
    if (len > cap - *pos - 1) {
        return -1;
    }
    memcpy(dst + *pos, src, len);
    *pos += len;
    dst[*pos] = '\0';
    return 0;
}

static const char *alpm_strip_leading(const char *path) {
    if (!path) return "";
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
    }
    while (*path == '/') {
        path++;
    }
    return path;
}

/* Returns 1 if entry is a top-level ALPM dot-metadata file (.PKGINFO, .MTREE, etc.) */
static int alpm_is_dot_metadata(const char *path) {
    const char *p = alpm_strip_leading(path);
    if (strcmp(p, ".PKGINFO") == 0 ||
        strcmp(p, ".MTREE") == 0 ||
        strcmp(p, ".BUILDINFO") == 0 ||
        strcmp(p, ".INSTALL") == 0 ||
        strcmp(p, ".CHANGELOG") == 0) {
        return 1;
    }
    return 0;
}

static int alpm_path_is_jailed(const char *path, const char *linkname) {
    size_t plen;
    if (!path) return 0;
    if (strcmp(path, "..") == 0 || strncmp(path, "../", 3) == 0 ||
        strstr(path, "/../") != NULL) {
        return 0;
    }
    plen = strlen(path);
    if (plen >= 3 && strcmp(path + plen - 3, "/..") == 0) {
        return 0;
    }
    if (linkname && linkname[0] != '\0') {
        size_t llen = strlen(linkname);
        if (strcmp(linkname, "..") == 0 || strncmp(linkname, "../", 3) == 0 ||
            strstr(linkname, "/../") != NULL) {
            return 0;
        }
        if (llen >= 3 && strcmp(linkname + llen - 3, "/..") == 0) {
            return 0;
        }
    }
    return 1;
}

/* Sniff compression codec from leading file magic bytes (zstd / gzip / xz / raw TAR) */
static utility_format_t alpm_sniff_file_codec(const char *filepath) {
    unsigned char hdr[6];
    ssize_t n;
    int fd;

    fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        return UTILITY_FMT_UNKNOWN;
    }
    memset(hdr, 0, sizeof(hdr));
    n = read(fd, hdr, sizeof(hdr));
    close(fd);
    if (n < 2) {
        return UTILITY_FMT_UNKNOWN;
    }
    if (n >= 4 && hdr[0] == 0x28U && hdr[1] == 0xB5U && hdr[2] == 0x2FU && hdr[3] == 0xFDU) {
        return UTILITY_FMT_ZSTD;
    }
    if (hdr[0] == 0x1FU && hdr[1] == 0x8BU) {
        return UTILITY_FMT_GZIP;
    }
    if (n >= 6 && hdr[0] == 0xFDU && hdr[1] == 0x37U && hdr[2] == 0x7AU &&
        hdr[3] == 0x58U && hdr[4] == 0x5AU && hdr[5] == 0x00U) {
        return UTILITY_FMT_XZ;
    }
    return UTILITY_FMT_RAW;
}

static utility_matter_status_t alpm_run_tar_pass(
    const char *archive_path,
    utility_tar_entry_cb cb,
    void *cb_ctx
) {
    utility_format_t fmt;
    int fd;
    utility_stream_t raw_s;
    utility_stream_t dec_s;
    utility_raw_fd_ctx_t fd_ctx;
    utility_flux_opts_t fopts;
    utility_tar_opts_t topts;
    utility_matter_status_t st;

    fmt = alpm_sniff_file_codec(archive_path);
    if (fmt == UTILITY_FMT_UNKNOWN) {
        return UTILITY_MATTER_ERR_IO;
    }

    fd = open(archive_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    utility_rawmatter_init_fd_stream(&raw_s, &fd_ctx, fd, 1, 0);

    memset(&topts, 0, sizeof(topts));
    topts.max_entry_bytes = (uint64_t)(128UL * 1024UL * 1024UL);
    topts.max_total_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    topts.strip_leading_dot = 1;

    if (fmt == UTILITY_FMT_RAW) {
        st = utility_submatter_iterate(&raw_s, &topts, cb, cb_ctx);
        utility_rawmatter_close(&raw_s);
        return st;
    }

    fopts.fmt = fmt;
    fopts.max_out_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    st = utility_fluxmatter_open_decompress(&raw_s, &fopts, &dec_s);
    if (st != UTILITY_MATTER_OK) {
        utility_rawmatter_close(&raw_s);
        return st;
    }
    st = utility_submatter_iterate(&dec_s, &topts, cb, cb_ctx);
    utility_rawmatter_close(&dec_s);
    utility_rawmatter_close(&raw_s);
    return st;
}

/* ============================================================================
 * 1. Authentic libalpm Version Comparator (epoch:pkgver-pkgrel)
 * ========================================================================== */

static void alpm_split_evr(
    const char *full,
    unsigned long *out_epoch,
    char *out_ver,
    size_t ver_sz,
    char *out_rel,
    size_t rel_sz,
    int *out_has_rel
) {
    const char *p = full ? full : "";
    const char *colon;
    const char *dash;
    size_t vlen;

    *out_epoch = 0UL;
    out_ver[0] = '\0';
    out_rel[0] = '\0';
    *out_has_rel = 0;

    colon = strchr(p, ':');
    if (colon && colon > p) {
        const char *q = p;
        int all_digits = 1;
        while (q < colon) {
            if (!isdigit((unsigned char)*q)) {
                all_digits = 0;
                break;
            }
            q++;
        }
        if (all_digits) {
            *out_epoch = strtoul(p, NULL, 10);
            p = colon + 1;
        }
    }

    dash = strrchr(p, '-');
    if (dash && dash > p) {
        vlen = (size_t)(dash - p);
        if (vlen >= ver_sz) vlen = ver_sz - 1U;
        memcpy(out_ver, p, vlen);
        out_ver[vlen] = '\0';
        alpm_copy_field(out_rel, rel_sz, dash + 1);
        *out_has_rel = 1;
    } else {
        alpm_copy_field(out_ver, ver_sz, p);
    }
}

/* Exact libalpm rpmvercmp algorithm (Arch vercmp semantics) */
static int alpm_rpmvercmp_seg(const char *a, const char *b) {
    const char *one = a;
    const char *two = b;

    if (strcmp(a, b) == 0) {
        return 0;
    }

    while (*one && *two) {
        const char *s1;
        const char *s2;
        int isnum;

        while (*one && !isalnum((unsigned char)*one)) one++;
        while (*two && !isalnum((unsigned char)*two)) two++;

        if (!(*one && *two)) {
            break;
        }

        /* Compare separator runs (if one had more non-alnum separators before this point) */
        if ((one - a) != (two - b)) {
            return ((one - a) < (two - b)) ? -1 : 1;
        }

        s1 = one;
        s2 = two;
        if (isdigit((unsigned char)*one)) {
            while (*one && isdigit((unsigned char)*one)) one++;
            while (*two && isdigit((unsigned char)*two)) two++;
            isnum = 1;
        } else {
            while (*one && isalpha((unsigned char)*one)) one++;
            while (*two && isalpha((unsigned char)*two)) two++;
            isnum = 0;
        }

        /* Numeric segment always wins over alphabetic segment */
        if (s2 == two) {
            return isnum ? 1 : -1;
        }

        if (isnum) {
            size_t len1;
            size_t len2;
            while (s1 < one && *s1 == '0') s1++;
            while (s2 < two && *s2 == '0') s2++;
            len1 = (size_t)(one - s1);
            len2 = (size_t)(two - s2);
            if (len1 != len2) {
                return (len1 > len2) ? 1 : -1;
            }
            if (len1 > 0) {
                int c = memcmp(s1, s2, len1);
                if (c != 0) return (c < 0) ? -1 : 1;
            }
        } else {
            size_t len1 = (size_t)(one - s1);
            size_t len2 = (size_t)(two - s2);
            size_t mlen = (len1 < len2) ? len1 : len2;
            int c = memcmp(s1, s2, mlen);
            if (c != 0) return (c < 0) ? -1 : 1;
            if (len1 != len2) return (len1 < len2) ? -1 : 1;
        }

        a = one;
        b = two;
    }

    /* End-of-string tie-breaking (libalpm rule: 1.0a < 1.0 < 1.0.a < 1.0.1) */
    if (!*one && !*two) {
        return 0;
    }
    if ((!*one && !isalpha((unsigned char)*two)) || isalpha((unsigned char)*one)) {
        return -1;
    }
    return 1;
}

int utility_tri_pkg_alpm_vercmp(const char *v1, const char *v2) {
    unsigned long e1 = 0UL, e2 = 0UL;
    char ver1[UTILITY_PKG_VER_MAX], ver2[UTILITY_PKG_VER_MAX];
    char rel1[UTILITY_PKG_VER_MAX], rel2[UTILITY_PKG_VER_MAX];
    int has_rel1 = 0, has_rel2 = 0;
    int rc;

    if (!v1 && !v2) return 0;
    if (!v1) return -1;
    if (!v2) return 1;
    if (strcmp(v1, v2) == 0) return 0;

    alpm_split_evr(v1, &e1, ver1, sizeof(ver1), rel1, sizeof(rel1), &has_rel1);
    alpm_split_evr(v2, &e2, ver2, sizeof(ver2), rel2, sizeof(rel2), &has_rel2);

    if (e1 != e2) {
        return (e1 < e2) ? -1 : 1;
    }

    rc = alpm_rpmvercmp_seg(ver1, ver2);
    if (rc != 0) {
        return rc;
    }

    /* libalpm only compares pkgrel when BOTH sides specify one */
    if (has_rel1 && has_rel2) {
        return alpm_rpmvercmp_seg(rel1, rel2);
    }
    return 0;
}

/* ============================================================================
 * 2. Streaming Arch .db TAR-desc Repository Indexer -> pkginfo.bin / autocomplete.bin
 * ========================================================================== */

typedef struct {
    const char           *repo_name;
    utility_pkg_record_t *records;
    size_t                count;
    size_t                cap;
    int                   oom;
} alpm_db_index_ctx_t;

static int alpm_db_push_record(alpm_db_index_ctx_t *ictx, const utility_pkg_record_t *rec) {
    if (!ictx || !rec || rec->name[0] == '\0') return 0;
    if (ictx->count == ictx->cap) {
        size_t ncap = (ictx->cap == 0) ? 64U : (ictx->cap * 2U);
        utility_pkg_record_t *nr;
        if (ncap > 500000U) {
            ictx->oom = 1;
            return -1;
        }
        nr = (utility_pkg_record_t *)realloc(ictx->records, ncap * sizeof(utility_pkg_record_t));
        if (!nr) {
            ictx->oom = 1;
            return -1;
        }
        ictx->records = nr;
        ictx->cap = ncap;
    }
    ictx->records[ictx->count++] = *rec;
    return 0;
}

static void alpm_parse_desc_text(const char *text, utility_pkg_record_t *out_rec) {
    const char *p = text;
    char section[64];

    memset(out_rec, 0, sizeof(*out_rec));
    section[0] = '\0';

    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[512];
        size_t clen = (len < sizeof(line) - 1U) ? len : (sizeof(line) - 1U);

        memcpy(line, p, clen);
        line[clen] = '\0';
        while (clen > 0 && (line[clen - 1] == '\r' || line[clen - 1] == ' ' || line[clen - 1] == '\t')) {
            line[--clen] = '\0';
        }

        if (clen == 0) {
            section[0] = '\0';
        } else if (line[0] == '%' && clen >= 3 && line[clen - 1] == '%') {
            alpm_copy_field(section, sizeof(section), line);
        } else if (section[0] != '\0') {
            if (strcmp(section, "%NAME%") == 0 && out_rec->name[0] == '\0') {
                alpm_copy_field(out_rec->name, sizeof(out_rec->name), line);
            } else if (strcmp(section, "%VERSION%") == 0 && out_rec->version[0] == '\0') {
                alpm_copy_field(out_rec->version, sizeof(out_rec->version), line);
            } else if (strcmp(section, "%ARCH%") == 0 && out_rec->arch[0] == '\0') {
                alpm_copy_field(out_rec->arch, sizeof(out_rec->arch), line);
            } else if (strcmp(section, "%FILENAME%") == 0 && out_rec->filename[0] == '\0') {
                alpm_copy_field(out_rec->filename, sizeof(out_rec->filename), line);
            } else if (strcmp(section, "%SHA256SUM%") == 0 && out_rec->sha256[0] == '\0') {
                alpm_copy_field(out_rec->sha256, sizeof(out_rec->sha256), line);
            } else if (strcmp(section, "%CSIZE%") == 0 && out_rec->size == 0) {
                out_rec->size = (uint64_t)strtoul(line, NULL, 10);
            }
        }

        if (!nl) break;
        p = nl + 1;
    }
}

static utility_matter_status_t alpm_on_db_tar_entry(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream,
    void                  *user_ctx
) {
    alpm_db_index_ctx_t *ictx = (alpm_db_index_ctx_t *)user_ctx;
    const char *p;
    size_t plen;
    char *buf;
    size_t cap;
    size_t total = 0;
    utility_pkg_record_t rec;

    if (!entry || !ictx) return UTILITY_MATTER_ERR_INVAL;
    if (entry->type != UTILITY_ENTRY_REG || !payload_stream) {
        return UTILITY_MATTER_OK;
    }

    p = alpm_strip_leading(entry->path);
    plen = strlen(p);
    /* Match "<pkg>-<ver>/desc" or top-level "desc" */
    if (!((plen == 4 && strcmp(p, "desc") == 0) ||
          (plen > 5 && strcmp(p + plen - 5, "/desc") == 0))) {
        return UTILITY_MATTER_OK;
    }

    if (entry->size > (uint64_t)(256UL * 1024UL)) {
        return UTILITY_MATTER_ERR_LIMIT;
    }
    cap = (size_t)entry->size + 1U;
    buf = (char *)malloc(cap);
    if (!buf) {
        ictx->oom = 1;
        return UTILITY_MATTER_ERR_NOMEM;
    }
    while (total < (size_t)entry->size) {
        size_t got = 0;
        utility_matter_status_t st = utility_rawmatter_read(
            payload_stream, buf + total, (size_t)entry->size - total, &got
        );
        if (st != UTILITY_MATTER_OK) {
            free(buf);
            return st;
        }
        if (got == 0) break;
        total += got;
    }
    buf[total] = '\0';

    alpm_parse_desc_text(buf, &rec);
    free(buf);

    if (rec.name[0] != '\0') {
        if (alpm_db_push_record(ictx, &rec) != 0) {
            return UTILITY_MATTER_ERR_NOMEM;
        }
        if (s_alpm_hooks_active && s_alpm_hooks.db_hook) {
            (void)s_alpm_hooks.db_hook(
                ictx->repo_name ? ictx->repo_name : "core",
                rec.name,
                rec.version,
                s_alpm_hooks.db_ctx
            );
        }
    }
    return UTILITY_MATTER_OK;
}

static utility_error_t alpm_index_from_file(
    const utility_tri_cfg_t *cfg,
    const char *db_path,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    alpm_db_index_ctx_t ictx;
    utility_matter_status_t mst;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg || !db_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    memset(&ictx, 0, sizeof(ictx));
    ictx.repo_name = cfg->arch_repo_name[0] ? cfg->arch_repo_name : "core";

    mst = alpm_run_tar_pass(db_path, alpm_on_db_tar_entry, &ictx);
    if (ictx.oom) {
        free(ictx.records);
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    if (mst != UTILITY_MATTER_OK) {
        free(ictx.records);
        return UTILITY_ERR_PROTOCOL;
    }

    rc = utility_tri_pkg_write_binary_stores(&paths, ictx.records, ictx.count);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)ictx.count;
    }
    free(ictx.records);
    return rc;
}

static long alpm_fp_sink_write(const void *buf, size_t len, void *ctx) {
    FILE *fp = (FILE *)ctx;
    if (!fp) return (long)UTILITY_ERROR_NULL_POINTER;
    if (!buf && len == 0) {
        return (fflush(fp) == 0) ? 0 : (long)UTILITY_ERROR;
    }
    if (len == 0) return 0;
    return (fwrite(buf, 1U, len, fp) == len) ? (long)len : (long)UTILITY_ERROR;
}

static utility_error_t alpm_sync_index(
    const utility_tri_cfg_t *cfg,
    utility_progress_fn progress_cb,
    void *progress_ctx,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    char db_url[UTILITY_CFG_URL_MAX];
    char tmp_db[UTILITY_CFG_PATH_MAX];
    const char *repo;
    const char *mirror;
    size_t mlen;
    size_t pos = 0;
    utility_net_session_t *sess;
    utility_net_req_t req;
    utility_net_resp_t resp;
    FILE *fp;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg) return UTILITY_ERROR_NULL_POINTER;

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) return rc;

    rc = utility_tri_pkg_mkdir_p(paths.cache_dir, 0755);
    if (rc != UTILITY_SUCCESS) return rc;

    mirror = cfg->arch_mirror_url[0] ? cfg->arch_mirror_url : UTILITY_DEFAULT_ARCH_MIRROR_URL;
    repo = cfg->arch_repo_name[0] ? cfg->arch_repo_name : UTILITY_DEFAULT_ARCH_REPO_NAME;
    mlen = strlen(mirror);
    while (mlen > 0 && mirror[mlen - 1] == '/') mlen--;

    db_url[0] = '\0';
    if (mlen >= sizeof(db_url) - 32U) return UTILITY_ERROR_BUFFER_OVERFLOW;
    memcpy(db_url, mirror, mlen);
    pos = mlen;
    db_url[pos] = '\0';
    if (alpm_append_str(db_url, sizeof(db_url), &pos, "/") != 0 ||
        alpm_append_str(db_url, sizeof(db_url), &pos, repo) != 0 ||
        alpm_append_str(db_url, sizeof(db_url), &pos, ".db") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    pos = 0;
    tmp_db[0] = '\0';
    if (alpm_append_str(tmp_db, sizeof(tmp_db), &pos, paths.cache_dir) != 0 ||
        alpm_append_str(tmp_db, sizeof(tmp_db), &pos, "/") != 0 ||
        alpm_append_str(tmp_db, sizeof(tmp_db), &pos, repo) != 0 ||
        alpm_append_str(tmp_db, sizeof(tmp_db), &pos, ".db.tmp") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    if (progress_cb) progress_cb(10, 100, progress_ctx);

    sess = utility_net_session_create(cfg, UTILITY_PROTO_HTTP1_1);
    if (!sess) return UTILITY_ERROR_MEMORY_ALLOCATION;

    fp = fopen(tmp_db, "wb");
    if (!fp) {
        utility_net_session_destroy(sess);
        return UTILITY_ERROR;
    }

    memset(&req, 0, sizeof(req));
    req.method = "GET";
    req.url = db_url;
    req.body_sink = alpm_fp_sink_write;
    req.body_sink_ctx = fp;

    rc = utility_net_execute(sess, &req, &resp);
    fclose(fp);
    utility_net_session_destroy(sess);

    if (rc != UTILITY_SUCCESS || resp.status_code < 200 || resp.status_code >= 300) {
        (void)unlink(tmp_db);
        return (rc != UTILITY_SUCCESS) ? rc : UTILITY_ERROR;
    }

    if (progress_cb) progress_cb(70, 100, progress_ctx);

    rc = alpm_index_from_file(cfg, tmp_db, out_pkg_count);
    (void)unlink(tmp_db);

    if (rc == UTILITY_SUCCESS && progress_cb) {
        progress_cb(100, 100, progress_ctx);
    }
    return rc;
}

static utility_error_t alpm_build_download_jobs(
    const utility_tri_cfg_t *cfg,
    const char *const *pkg_names,
    size_t pkg_count,
    utility_dl_job_t *out_jobs,
    char (*url_bufs)[UTILITY_CFG_URL_MAX],
    char (*dest_bufs)[UTILITY_CFG_PATH_MAX],
    char (*sha_bufs)[65],
    size_t *out_job_count
) {
    utility_repo_paths_t paths;
    utility_error_t rc;
    const char *mirror;
    size_t mlen;
    size_t i;

    if (out_job_count) *out_job_count = 0;
    if (!cfg || !pkg_names || !out_jobs || !url_bufs || !dest_bufs || !sha_bufs) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) return rc;

    rc = utility_tri_pkg_mkdir_p(paths.cache_dir, 0755);
    if (rc != UTILITY_SUCCESS) return rc;

    mirror = cfg->arch_mirror_url[0] ? cfg->arch_mirror_url : UTILITY_DEFAULT_ARCH_MIRROR_URL;
    mlen = strlen(mirror);
    while (mlen > 0 && mirror[mlen - 1] == '/') mlen--;

    for (i = 0; i < pkg_count; i++) {
        utility_pkg_record_t rec;
        const char *slash;
        const char *base;
        size_t pos;

        rc = utility_pkginfo_lookup(paths.pkginfo_bin, pkg_names[i], &rec);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        if (rec.filename[0] == '\0') {
            return UTILITY_ERR_PROTOCOL;
        }

        if (mlen + 1U + strlen(rec.filename) >= UTILITY_CFG_URL_MAX) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        memcpy(url_bufs[i], mirror, mlen);
        pos = mlen;
        url_bufs[i][pos] = '\0';
        if (rec.filename[0] != '/') {
            (void)alpm_append_str(url_bufs[i], UTILITY_CFG_URL_MAX, &pos, "/");
        }
        (void)alpm_append_str(url_bufs[i], UTILITY_CFG_URL_MAX, &pos, rec.filename);

        slash = strrchr(rec.filename, '/');
        base = slash ? (slash + 1) : rec.filename;
        pos = 0;
        dest_bufs[i][0] = '\0';
        if (alpm_append_str(dest_bufs[i], UTILITY_CFG_PATH_MAX, &pos, paths.cache_dir) != 0 ||
            alpm_append_str(dest_bufs[i], UTILITY_CFG_PATH_MAX, &pos, "/") != 0 ||
            alpm_append_str(dest_bufs[i], UTILITY_CFG_PATH_MAX, &pos, base) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }

        alpm_copy_field(sha_bufs[i], 65U, rec.sha256);

        memset(&out_jobs[i], 0, sizeof(out_jobs[i]));
        out_jobs[i].url = url_bufs[i];
        out_jobs[i].dest_path = dest_bufs[i];
        out_jobs[i].expected_sha256 = sha_bufs[i][0] ? sha_bufs[i] : NULL;
    }

    if (out_job_count) *out_job_count = pkg_count;
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * 3. .PKGINFO Parser + Gate 4A Zero-Disk-Touch Audit + Gate 4B Jailed Commit
 * ========================================================================== */

typedef struct {
    char     name[UTILITY_PKG_NAME_MAX];
    char     version[UTILITY_PKG_VER_MAX];
    char     arch[UTILITY_PKG_ARCH_MAX];
    char     pkgdesc[256];
    uint64_t installed_size;
    int      has_pkginfo;
    int      has_install_script;
} alpm_pkginfo_t;

static void alpm_parse_pkginfo_text(const char *text, alpm_pkginfo_t *out_info) {
    const char *p = text;

    memset(out_info, 0, sizeof(*out_info));
    out_info->has_pkginfo = 1;

    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[512];
        size_t clen = (len < sizeof(line) - 1U) ? len : (sizeof(line) - 1U);
        char *eq;

        memcpy(line, p, clen);
        line[clen] = '\0';
        while (clen > 0 && (line[clen - 1] == '\r' || line[clen - 1] == ' ' || line[clen - 1] == '\t')) {
            line[--clen] = '\0';
        }

        if (line[0] != '#' && line[0] != '\0') {
            eq = strchr(line, '=');
            if (eq) {
                char key[64];
                *eq = '\0';
                alpm_copy_field(key, sizeof(key), line);
                if (strcmp(key, "pkgname") == 0 && out_info->name[0] == '\0') {
                    alpm_copy_field(out_info->name, sizeof(out_info->name), eq + 1);
                } else if (strcmp(key, "pkgver") == 0 && out_info->version[0] == '\0') {
                    alpm_copy_field(out_info->version, sizeof(out_info->version), eq + 1);
                } else if (strcmp(key, "arch") == 0 && out_info->arch[0] == '\0') {
                    alpm_copy_field(out_info->arch, sizeof(out_info->arch), eq + 1);
                } else if (strcmp(key, "pkgdesc") == 0 && out_info->pkgdesc[0] == '\0') {
                    alpm_copy_field(out_info->pkgdesc, sizeof(out_info->pkgdesc), eq + 1);
                } else if (strcmp(key, "size") == 0) {
                    out_info->installed_size = (uint64_t)strtoul(eq + 1, NULL, 10);
                }
            }
        }

        if (!nl) break;
        p = nl + 1;
    }
}

typedef struct {
    char *path;
    int   is_dir;
} alpm_manifest_entry_t;

typedef struct {
    const char            *expected_arch;
    alpm_pkginfo_t         info;
    alpm_manifest_entry_t *manifest;
    size_t                 manifest_count;
    size_t                 manifest_cap;
    utility_error_t        audit_err;
} alpm_audit_ctx_t;

static void alpm_audit_free(alpm_audit_ctx_t *actx) {
    size_t i;
    if (!actx) return;
    for (i = 0; i < actx->manifest_count; i++) {
        free(actx->manifest[i].path);
    }
    free(actx->manifest);
    actx->manifest = NULL;
    actx->manifest_count = 0;
    actx->manifest_cap = 0;
}

static int alpm_audit_record_manifest(alpm_audit_ctx_t *actx, const char *path, int is_dir) {
    const char *p = alpm_strip_leading(path);
    size_t len = strlen(p);
    char *dup;

    while (len > 0 && p[len - 1] == '/') len--;
    if (len == 0 || strcmp(p, ".") == 0) return 0;

    if (actx->manifest_count == actx->manifest_cap) {
        size_t ncap = (actx->manifest_cap == 0) ? 32U : (actx->manifest_cap * 2U);
        alpm_manifest_entry_t *nm = (alpm_manifest_entry_t *)realloc(
            actx->manifest, ncap * sizeof(alpm_manifest_entry_t)
        );
        if (!nm) return -1;
        actx->manifest = nm;
        actx->manifest_cap = ncap;
    }
    dup = (char *)malloc(len + 1U);
    if (!dup) return -1;
    memcpy(dup, p, len);
    dup[len] = '\0';
    actx->manifest[actx->manifest_count].path = dup;
    actx->manifest[actx->manifest_count].is_dir = is_dir;
    actx->manifest_count++;
    return 0;
}

static utility_matter_status_t alpm_audit_tar_cb(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream,
    void                  *user_ctx
) {
    alpm_audit_ctx_t *actx = (alpm_audit_ctx_t *)user_ctx;
    const char *rel;

    if (!entry || !actx) return UTILITY_MATTER_ERR_INVAL;
    if (!alpm_path_is_jailed(entry->path, entry->linkname)) {
        actx->audit_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    rel = alpm_strip_leading(entry->path);
    if (rel[0] == '\0' || strcmp(rel, ".") == 0) {
        return UTILITY_MATTER_OK;
    }

    /* Guardrail #1: Intercept top-level ALPM dot-metadata (.PKGINFO, .MTREE, .BUILDINFO, .INSTALL) */
    if (alpm_is_dot_metadata(rel)) {
        if (strcmp(rel, ".INSTALL") == 0) {
            actx->info.has_install_script = 1;
        }
        if (strcmp(rel, ".PKGINFO") == 0 && payload_stream && entry->size <= (uint64_t)(256UL * 1024UL)) {
            char *pbuf = (char *)malloc((size_t)entry->size + 1U);
            size_t total = 0;
            if (!pbuf) {
                actx->audit_err = UTILITY_ERROR_MEMORY_ALLOCATION;
                return UTILITY_MATTER_ERR_NOMEM;
            }
            while (total < (size_t)entry->size) {
                size_t got = 0;
                utility_matter_status_t st = utility_rawmatter_read(
                    payload_stream, pbuf + total, (size_t)entry->size - total, &got
                );
                if (st != UTILITY_MATTER_OK) {
                    free(pbuf);
                    actx->audit_err = UTILITY_ERROR;
                    return st;
                }
                if (got == 0) break;
                total += got;
            }
            pbuf[total] = '\0';
            alpm_parse_pkginfo_text(pbuf, &actx->info);
            free(pbuf);

            /* Validate package architecture immediately */
            if (actx->info.arch[0] != '\0') {
                const char *pkg_norm = utility_tri_pkg_norm_arch(actx->info.arch);
                if (strcmp(pkg_norm, "all") != 0 && strcmp(pkg_norm, actx->expected_arch) != 0) {
                    actx->audit_err = UTILITY_ERR_ARCH_MISMATCH;
                    return UTILITY_MATTER_ERR_FORMAT;
                }
            }
        }
        return UTILITY_MATTER_OK;
    }

    if (alpm_audit_record_manifest(actx, rel, (entry->type == UTILITY_ENTRY_DIR) ? 1 : 0) != 0) {
        actx->audit_err = UTILITY_ERROR_MEMORY_ALLOCATION;
        return UTILITY_MATTER_ERR_NOMEM;
    }

    /* Pre-write ELF e_machine ArchGate check (including rejecting native ELF inside 'any' pkgs) */
    if (entry->type == UTILITY_ENTRY_REG && payload_stream && entry->size >= 20U) {
        unsigned char elf_hdr[64];
        size_t got = 0;
        size_t want = (entry->size < 64U) ? (size_t)entry->size : 64U;
        const char *eff_elf_arch = actx->expected_arch;

        if (actx->info.arch[0] != '\0' &&
            strcmp(utility_tri_pkg_norm_arch(actx->info.arch), "all") == 0) {
            eff_elf_arch = "all";
        }

        while (got < want) {
            size_t chunk = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                payload_stream, elf_hdr + got, want - got, &chunk
            );
            if (st != UTILITY_MATTER_OK) {
                actx->audit_err = UTILITY_ERROR;
                return st;
            }
            if (chunk == 0) break;
            got += chunk;
        }

        if (utility_tri_pkg_check_elf_arch(elf_hdr, got, eff_elf_arch) != UTILITY_SUCCESS) {
            actx->audit_err = UTILITY_ERR_ARCH_MISMATCH;
            return UTILITY_MATTER_ERR_FORMAT;
        }
    }

    return UTILITY_MATTER_OK;
}

typedef struct {
    const char      *target_root;
    const char      *meta_dir; /* Where quarantined dot-metadata (.PKGINFO/.MTREE/...) is stored */
    utility_error_t  extract_err;
} alpm_extract_ctx_t;

static int alpm_ensure_parent_dir(const char *full_path) {
    char parent[PATH_MAX];
    char *slash;
    size_t len = strlen(full_path);
    if (len >= sizeof(parent)) return -1;
    memcpy(parent, full_path, len + 1U);
    slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        if (utility_tri_pkg_mkdir_p(parent, 0755) != UTILITY_SUCCESS) {
            return -1;
        }
    }
    return 0;
}

static utility_matter_status_t alpm_write_stream_file(
    const char *full_path,
    mode_t mode,
    utility_stream_t *payload_stream,
    uint64_t filesize
) {
    int out_fd;
    mode_t fmode = (mode != 0) ? mode : 0644;

    if (alpm_ensure_parent_dir(full_path) != 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    (void)unlink(full_path);
    out_fd = open(full_path, O_WRONLY | O_CREAT | O_TRUNC, fmode);
    if (out_fd < 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    if (payload_stream && filesize > 0U) {
        unsigned char buf[8192];
        uint64_t rem = filesize;
        while (rem > 0U) {
            size_t want = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(payload_stream, buf, want, &got);
            if (st != UTILITY_MATTER_OK) {
                close(out_fd);
                return st;
            }
            if (got == 0) break;
            {
                size_t off = 0;
                while (off < got) {
                    ssize_t w = write(out_fd, buf + off, got - off);
                    if (w < 0) {
                        if (errno == EINTR) continue;
                        close(out_fd);
                        return UTILITY_MATTER_ERR_IO;
                    }
                    off += (size_t)w;
                }
            }
            rem -= (uint64_t)got;
        }
    }
    (void)chmod(full_path, fmode);
    close(out_fd);
    return UTILITY_MATTER_OK;
}

static utility_matter_status_t alpm_extract_tar_cb(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream,
    void                  *user_ctx
) {
    alpm_extract_ctx_t *ectx = (alpm_extract_ctx_t *)user_ctx;
    const char *rel;
    char full[PATH_MAX];
    size_t pos = 0;
    mode_t fmode;

    if (!entry || !ectx) return UTILITY_MATTER_ERR_INVAL;
    if (!alpm_path_is_jailed(entry->path, entry->linkname)) {
        ectx->extract_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    rel = alpm_strip_leading(entry->path);
    if (rel[0] == '\0' || strcmp(rel, ".") == 0) {
        return UTILITY_MATTER_OK;
    }

    /* Guardrail #1: Quarantine ALPM dot-metadata into meta_dir (NEVER target_root) */
    if (alpm_is_dot_metadata(rel)) {
        if (ectx->meta_dir && ectx->meta_dir[0] != '\0' && entry->type == UTILITY_ENTRY_REG) {
            full[0] = '\0';
            pos = 0;
            if (alpm_append_str(full, sizeof(full), &pos, ectx->meta_dir) == 0 &&
                alpm_append_str(full, sizeof(full), &pos, "/") == 0 &&
                alpm_append_str(full, sizeof(full), &pos, rel) == 0) {
                utility_matter_status_t st = alpm_write_stream_file(full, 0644, payload_stream, entry->size);
                if (st != UTILITY_MATTER_OK) {
                    ectx->extract_err = UTILITY_ERROR;
                    return st;
                }
            }
        }
        return UTILITY_MATTER_OK;
    }

    full[0] = '\0';
    if (alpm_append_str(full, sizeof(full), &pos, ectx->target_root) != 0) {
        ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
        return UTILITY_MATTER_ERR_LIMIT;
    }
    if (pos > 0 && full[pos - 1] != '/') {
        if (alpm_append_str(full, sizeof(full), &pos, "/") != 0) {
            ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
            return UTILITY_MATTER_ERR_LIMIT;
        }
    }
    if (alpm_append_str(full, sizeof(full), &pos, rel) != 0) {
        ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
        return UTILITY_MATTER_ERR_LIMIT;
    }

    fmode = (mode_t)(entry->mode & 07777U);

    if (entry->type == UTILITY_ENTRY_DIR) {
        if (utility_tri_pkg_mkdir_p(full, fmode ? fmode : 0755) != UTILITY_SUCCESS) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_SYMLINK) {
        if (alpm_ensure_parent_dir(full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        (void)unlink(full);
        if (symlink(entry->linkname, full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_HARDLINK) {
        const char *lrel = alpm_strip_leading(entry->linkname);
        char target_full[PATH_MAX];
        size_t tpos = 0;
        target_full[0] = '\0';
        if (alpm_append_str(target_full, sizeof(target_full), &tpos, ectx->target_root) != 0 ||
            (tpos > 0 && target_full[tpos - 1] != '/' && alpm_append_str(target_full, sizeof(target_full), &tpos, "/") != 0) ||
            alpm_append_str(target_full, sizeof(target_full), &tpos, lrel) != 0) {
            ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
            return UTILITY_MATTER_ERR_LIMIT;
        }
        if (alpm_ensure_parent_dir(full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        (void)unlink(full);
        if (link(target_full, full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_REG) {
        utility_matter_status_t st = alpm_write_stream_file(full, fmode, payload_stream, entry->size);
        if (st != UTILITY_MATTER_OK) {
            ectx->extract_err = UTILITY_ERROR;
            return st;
        }
    }
    return UTILITY_MATTER_OK;
}

static utility_error_t alpm_install_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_path,
    const char *expected_sha256,
    const char *expected_arch
) {
    int is_live_root = 0;
    const char *eff_arch;
    utility_repo_paths_t paths;
    alpm_audit_ctx_t actx;
    alpm_extract_ctx_t ectx;
    utility_matter_status_t mst;
    utility_error_t rc;
    char ctrl_dir[UTILITY_CFG_PATH_MAX];
    char manifest_path[UTILITY_CFG_PATH_MAX];

    if (!cfg || !pkg_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    /* GATE 1: Hard Live-Root "/" Double-Latch */
    rc = utility_tri_cfg_check_live_root(cfg, &is_live_root);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    (void)is_live_root;

    /* GATE 2: Arch Normalization */
    eff_arch = utility_tri_pkg_norm_arch(
        (expected_arch && expected_arch[0] != '\0') ? expected_arch : cfg->arch
    );

    /* GATE 3: Full-Stream SHA-256 Verification when expected_sha256 is supplied */
    if (expected_sha256 && expected_sha256[0] != '\0') {
        utility_sha256_sink_t hs;
        utility_stream_t in_s;
        utility_raw_fd_ctx_t fd_ctx;
        int fd = open(pkg_path, O_RDONLY);
        if (fd < 0) return UTILITY_ERROR;
        utility_sha256_sink_init(&hs, NULL, NULL, expected_sha256);
        utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
        rc = utility_stream_pump_to_sink(&in_s, utility_sha256_sink_write, &hs, NULL);
        utility_rawmatter_close(&in_s);
        if (rc != UTILITY_SUCCESS) return rc;
    }

    /* GATE 4A: ZERO-DISK-TOUCH In-Memory TAR Audit (.PKGINFO + ArchGate + Jail + Manifest) */
    memset(&actx, 0, sizeof(actx));
    actx.expected_arch = eff_arch;
    actx.audit_err = UTILITY_SUCCESS;

    mst = alpm_run_tar_pass(pkg_path, alpm_audit_tar_cb, &actx);
    if (actx.audit_err != UTILITY_SUCCESS) {
        rc = actx.audit_err;
        alpm_audit_free(&actx);
        return rc;
    }
    if (mst != UTILITY_MATTER_OK) {
        alpm_audit_free(&actx);
        return UTILITY_ERR_PROTOCOL;
    }
    if (!actx.info.has_pkginfo || actx.info.name[0] == '\0') {
        alpm_audit_free(&actx);
        return UTILITY_ERR_PROTOCOL;
    }

    /* Optional OpenPGP .sig verification seam (Layer 2 crypto hook) */
    if (s_alpm_hooks_active && s_alpm_hooks.verify_sig) {
        rc = s_alpm_hooks.verify_sig(pkg_path, actx.info.name, actx.info.version, s_alpm_hooks.verify_sig_ctx);
        if (rc != UTILITY_SUCCESS) {
            alpm_audit_free(&actx);
            return rc;
        }
    }

    /* Optional Layer 2 policy seam before committing files to target_root */
    if (s_alpm_hooks_active && s_alpm_hooks.policy_hook) {
        rc = s_alpm_hooks.policy_hook(actx.info.name, "pre-install", actx.info.version, s_alpm_hooks.policy_ctx);
        if (rc != UTILITY_SUCCESS) {
            alpm_audit_free(&actx);
            return rc;
        }
    }

    /* GATE 4B: 100% Verified -> Jailed Commit + Dot-Metadata Quarantine + FHS/ld + Binary DB */
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) {
        alpm_audit_free(&actx);
        return rc;
    }
    rc = utility_tri_pkg_mkdir_p(cfg->target_root, 0755);
    if (rc != UTILITY_SUCCESS) {
        alpm_audit_free(&actx);
        return rc;
    }

    ctrl_dir[0] = '\0';
    manifest_path[0] = '\0';
    if (strstr(actx.info.name, "..") == NULL && strchr(actx.info.name, '/') == NULL) {
        size_t pos = 0;
        if (alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, paths.installed_dir) == 0 &&
            alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, "/") == 0 &&
            alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, actx.info.name) == 0) {
            (void)utility_tri_pkg_mkdir_p(ctrl_dir, 0755);
        } else {
            ctrl_dir[0] = '\0';
        }
    }

    memset(&ectx, 0, sizeof(ectx));
    ectx.target_root = cfg->target_root;
    ectx.meta_dir = ctrl_dir;
    ectx.extract_err = UTILITY_SUCCESS;

    mst = alpm_run_tar_pass(pkg_path, alpm_extract_tar_cb, &ectx);
    if (mst != UTILITY_MATTER_OK || ectx.extract_err != UTILITY_SUCCESS) {
        rc = (ectx.extract_err != UTILITY_SUCCESS) ? ectx.extract_err : UTILITY_ERROR;
        alpm_audit_free(&actx);
        return rc;
    }

    /* Reconcile FHS & dynamic linker symlinks inside target sysroot */
    (void)utility_tri_pkg_reconcile_fhs_ld(cfg->target_root, eff_arch);

    /* Persist files.list manifest and atomic binary DB records */
    if (ctrl_dir[0] != '\0') {
        size_t mpos = 0;
        size_t i;
        FILE *mfp;
        utility_installed_record_t irec;

        if (alpm_append_str(manifest_path, sizeof(manifest_path), &mpos, ctrl_dir) == 0 &&
            alpm_append_str(manifest_path, sizeof(manifest_path), &mpos, "/files.list") == 0) {
            mfp = fopen(manifest_path, "w");
            if (mfp) {
                for (i = 0; i < actx.manifest_count; i++) {
                    fprintf(mfp, "%c %s\n",
                            actx.manifest[i].is_dir ? 'D' : 'F',
                            actx.manifest[i].path);
                }
                fclose(mfp);
            }
        }

        memset(&irec, 0, sizeof(irec));
        alpm_copy_field(irec.name, sizeof(irec.name), actx.info.name);
        alpm_copy_field(irec.version, sizeof(irec.version), actx.info.version[0] ? actx.info.version : "0");
        alpm_copy_field(irec.arch, sizeof(irec.arch), actx.info.arch[0] ? actx.info.arch : eff_arch);
        alpm_copy_field(irec.manifest, sizeof(irec.manifest), manifest_path);
        irec.install_time = (uint64_t)time(NULL);
        irec.file_count = (uint32_t)actx.manifest_count;
        irec.flags = 0U;

        rc = utility_tri_pkg_record_installed(&paths, &irec);
        if (rc == UTILITY_SUCCESS && s_alpm_hooks_active && s_alpm_hooks.policy_hook) {
            (void)s_alpm_hooks.policy_hook(actx.info.name, "post-install", actx.info.version, s_alpm_hooks.policy_ctx);
        }
        alpm_audit_free(&actx);
        return rc;
    }

    alpm_audit_free(&actx);
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * 4. LIFO Manifest Uninstall Primitive (alpm_remove_primitive)
 * ========================================================================== */

static utility_error_t alpm_remove_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_name
) {
    int is_live_root = 0;
    utility_repo_paths_t paths;
    utility_installed_record_t irec;
    utility_error_t rc;
    FILE *mfp;
    char **file_list = NULL;
    size_t file_cnt = 0, file_cap = 0;
    char **dir_list = NULL;
    size_t dir_cnt = 0, dir_cap = 0;
    char line[PATH_MAX + 8];
    size_t i;
    char ctrl_dir[UTILITY_CFG_PATH_MAX];

    if (!cfg || !pkg_name || pkg_name[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (strstr(pkg_name, "..") != NULL || strchr(pkg_name, '/') != NULL) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    /* GATE 1: Hard Live-Root "/" Double-Latch */
    rc = utility_tri_cfg_check_live_root(cfg, &is_live_root);
    if (rc != UTILITY_SUCCESS) return rc;
    (void)is_live_root;

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) return rc;

    rc = utility_installed_pkg_lookup(paths.installed_pkg_bin, pkg_name, &irec);
    if (rc != UTILITY_SUCCESS) return rc;

    if (s_alpm_hooks_active && s_alpm_hooks.policy_hook) {
        rc = s_alpm_hooks.policy_hook(pkg_name, "pre-remove", irec.version, s_alpm_hooks.policy_ctx);
        if (rc != UTILITY_SUCCESS) return rc;
    }

    if (irec.manifest[0] != '\0') {
        mfp = fopen(irec.manifest, "r");
        if (mfp) {
            while (fgets(line, (int)sizeof(line), mfp) != NULL) {
                size_t len = strlen(line);
                char kind;
                const char *rel;
                char *dup;

                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                    line[--len] = '\0';
                }
                if (len < 3 || line[1] != ' ') continue;
                kind = line[0];
                rel = line + 2;
                if (!alpm_path_is_jailed(rel, NULL)) continue;

                dup = (char *)malloc(strlen(rel) + 1U);
                if (!dup) continue;
                strcpy(dup, rel);

                if (kind == 'D') {
                    if (dir_cnt == dir_cap) {
                        size_t nc = (dir_cap == 0) ? 16U : (dir_cap * 2U);
                        char **nd = (char **)realloc(dir_list, nc * sizeof(char *));
                        if (!nd) { free(dup); continue; }
                        dir_list = nd;
                        dir_cap = nc;
                    }
                    dir_list[dir_cnt++] = dup;
                } else {
                    if (file_cnt == file_cap) {
                        size_t nc = (file_cap == 0) ? 32U : (file_cap * 2U);
                        char **nf = (char **)realloc(file_list, nc * sizeof(char *));
                        if (!nf) { free(dup); continue; }
                        file_list = nf;
                        file_cap = nc;
                    }
                    file_list[file_cnt++] = dup;
                }
            }
            fclose(mfp);
        }
    }

    /* LIFO unlink all files/symlinks */
    for (i = file_cnt; i > 0; i--) {
        char full[PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (alpm_append_str(full, sizeof(full), &pos, cfg->target_root) == 0 &&
            (pos == 0 || full[pos - 1] == '/' || alpm_append_str(full, sizeof(full), &pos, "/") == 0) &&
            alpm_append_str(full, sizeof(full), &pos, file_list[i - 1]) == 0) {
            (void)unlink(full);
        }
        free(file_list[i - 1]);
    }
    free(file_list);

    /* LIFO rmdir empty package directories */
    for (i = dir_cnt; i > 0; i--) {
        char full[PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (alpm_append_str(full, sizeof(full), &pos, cfg->target_root) == 0 &&
            (pos == 0 || full[pos - 1] == '/' || alpm_append_str(full, sizeof(full), &pos, "/") == 0) &&
            alpm_append_str(full, sizeof(full), &pos, dir_list[i - 1]) == 0) {
            (void)rmdir(full);
        }
        free(dir_list[i - 1]);
    }
    free(dir_list);

    /* Clean up quarantined dot-metadata & manifest under installed_dir */
    {
        static const char *const meta_names[6] = {
            "/files.list", "/.PKGINFO", "/.MTREE", "/.BUILDINFO", "/.INSTALL", "/.CHANGELOG"
        };
        size_t pos = 0;
        size_t m;
        ctrl_dir[0] = '\0';
        if (alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, paths.installed_dir) == 0 &&
            alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, "/") == 0 &&
            alpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, pkg_name) == 0) {
            for (m = 0; m < 6U; m++) {
                char mf[UTILITY_CFG_PATH_MAX];
                size_t mp = 0;
                mf[0] = '\0';
                if (alpm_append_str(mf, sizeof(mf), &mp, ctrl_dir) == 0 &&
                    alpm_append_str(mf, sizeof(mf), &mp, meta_names[m]) == 0) {
                    (void)unlink(mf);
                }
            }
            (void)rmdir(ctrl_dir);
        }
    }

    rc = utility_tri_pkg_remove_installed(&paths, pkg_name);
    if (rc == UTILITY_SUCCESS && s_alpm_hooks_active && s_alpm_hooks.policy_hook) {
        (void)s_alpm_hooks.policy_hook(pkg_name, "post-remove", irec.version, s_alpm_hooks.policy_ctx);
    }
    return rc;
}

/* ============================================================================
 * 5. VTable Registration & Legacy Inspect / Extract APIs
 * ========================================================================== */

static int alpm_parse_local_desc(
    const char *desc_path,
    char *name_out, size_t name_sz,
    char *ver_out,  size_t ver_sz,
    char *arch_out, size_t arch_sz
) {
    FILE *fp;
    char line[512];
    int field = 0;

    name_out[0] = '\0';
    ver_out[0] = '\0';
    arch_out[0] = '\0';

    fp = fopen(desc_path, "rb");
    if (!fp) return -1;

    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                           line[len - 1] == ' '  || line[len - 1] == '\t')) {
            line[--len] = '\0';
        }
        if (len == 0) {
            field = 0;
            continue;
        }
        if (line[0] == '%') {
            if (strcmp(line, "%NAME%") == 0) field = 1;
            else if (strcmp(line, "%VERSION%") == 0) field = 2;
            else if (strcmp(line, "%ARCH%") == 0) field = 3;
            else field = 0;
            continue;
        }
        if (field == 1 && name_out[0] == '\0') {
            alpm_copy_field(name_out, name_sz, line);
        } else if (field == 2 && ver_out[0] == '\0') {
            alpm_copy_field(ver_out, ver_sz, line);
        } else if (field == 3 && arch_out[0] == '\0') {
            alpm_copy_field(arch_out, arch_sz, line);
        }
    }
    fclose(fp);
    return (name_out[0] != '\0' && ver_out[0] != '\0') ? 0 : -1;
}

/* Read-only host pacman local DB import into target root hybrid binary DB */
static utility_error_t alpm_sync_host(
    const utility_tri_cfg_t *cfg,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    utility_installed_record_t *recs = NULL;
    size_t count = 0;
    size_t cap = 0;
    const char *local_dir = "/var/lib/pacman/local";
    DIR *dp;
    struct dirent *ent;
    uint64_t now_ts;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0U;
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_ARCH, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    now_ts = (uint64_t)time(NULL);
    dp = opendir(local_dir);
    if (dp) {
        while ((ent = readdir(dp)) != NULL) {
            char desc_path[1024];
            char pkg_name[UTILITY_PKG_NAME_MAX];
            char pkg_ver[UTILITY_PKG_VER_MAX];
            char pkg_arch[UTILITY_PKG_ARCH_MAX];
            size_t dlen;
            size_t elen;

            if (ent->d_name[0] == '.') continue;
            if (strcmp(ent->d_name, "ALPM_DB_VERSION") == 0) continue;

            dlen = strlen(local_dir);
            elen = strlen(ent->d_name);
            if (dlen + 1U + elen + 6U >= sizeof(desc_path)) continue;
            memcpy(desc_path, local_dir, dlen);
            desc_path[dlen] = '/';
            memcpy(desc_path + dlen + 1U, ent->d_name, elen);
            memcpy(desc_path + dlen + 1U + elen, "/desc", 6U);

            if (alpm_parse_local_desc(desc_path, pkg_name, sizeof(pkg_name),
                                      pkg_ver, sizeof(pkg_ver),
                                      pkg_arch, sizeof(pkg_arch)) == 0) {
                utility_installed_record_t irec;
                memset(&irec, 0, sizeof(irec));
                alpm_copy_field(irec.name, sizeof(irec.name), pkg_name);
                alpm_copy_field(irec.version, sizeof(irec.version), pkg_ver);
                alpm_copy_field(irec.arch, sizeof(irec.arch),
                                pkg_arch[0] ? pkg_arch : cfg->arch);
                irec.install_time = now_ts;
                irec.file_count = 0U;
                irec.flags = 1U; /* Imported read-only from host */

                if (count == cap) {
                    size_t ncap = (cap == 0) ? 256U : (cap * 2U);
                    utility_installed_record_t *nr = (utility_installed_record_t *)realloc(
                        recs, ncap * sizeof(utility_installed_record_t)
                    );
                    if (!nr) {
                        free(recs);
                        closedir(dp);
                        return UTILITY_ERROR_MEMORY_ALLOCATION;
                    }
                    recs = nr;
                    cap = ncap;
                }
                recs[count++] = irec;
            }
        }
        closedir(dp);
    }

    rc = utility_tri_pkg_record_installed_batch(&paths, recs, count);
    free(recs);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)count;
    }
    return rc;
}

const utility_tri_repo_ops_t g_utility_tri_alpm_ops = {
    UTILITY_DISTRO_ARCH,
    "arch-alpm",
    alpm_sync_index,
    alpm_index_from_file,
    alpm_build_download_jobs,
    alpm_install_primitive,
    alpm_remove_primitive,
    alpm_sync_host
};

static utility_matter_status_t alpm_inspect_cb(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream,
    void                  *user_ctx
) {
    alpm_pkginfo_t *info = (alpm_pkginfo_t *)user_ctx;
    const char *rel = alpm_strip_leading(entry->path);
    if (strcmp(rel, ".PKGINFO") == 0 && payload_stream && entry->size <= (uint64_t)(256UL * 1024UL)) {
        char *buf = (char *)malloc((size_t)entry->size + 1U);
        size_t total = 0;
        if (!buf) return UTILITY_MATTER_ERR_NOMEM;
        while (total < (size_t)entry->size) {
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                payload_stream, buf + total, (size_t)entry->size - total, &got
            );
            if (st != UTILITY_MATTER_OK) { free(buf); return st; }
            if (got == 0) break;
            total += got;
        }
        buf[total] = '\0';
        alpm_parse_pkginfo_text(buf, info);
        free(buf);
    }
    return UTILITY_MATTER_OK;
}

utility_error_t utility_tri_pkg_alpm_inspect(const char *filepath) {
    alpm_pkginfo_t info;
    utility_matter_status_t mst;

    if (!filepath) return UTILITY_ERROR_NULL_POINTER;
    memset(&info, 0, sizeof(info));
    mst = alpm_run_tar_pass(filepath, alpm_inspect_cb, &info);
    if (mst != UTILITY_MATTER_OK || !info.has_pkginfo) {
        return UTILITY_ERR_PROTOCOL;
    }
    printf("Format      : Arch Linux ALPM (.pkg.tar.*)\n");
    printf("Package     : %s\n", info.name[0] ? info.name : "unknown");
    printf("Version     : %s\n", info.version[0] ? info.version : "0");
    printf("Arch        : %s\n", info.arch[0] ? info.arch : "unknown");
    if (info.pkgdesc[0] != '\0') {
        printf("Description : %s\n", info.pkgdesc);
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_alpm_extract(const char *filepath, const char *dest_dir) {
    alpm_extract_ctx_t ectx;
    utility_matter_status_t mst;

    if (!filepath || !dest_dir) return UTILITY_ERROR_NULL_POINTER;
    if (utility_tri_pkg_mkdir_p(dest_dir, 0755) != UTILITY_SUCCESS) {
        return UTILITY_ERROR;
    }
    memset(&ectx, 0, sizeof(ectx));
    ectx.target_root = dest_dir;
    ectx.meta_dir = NULL;
    ectx.extract_err = UTILITY_SUCCESS;

    mst = alpm_run_tar_pass(filepath, alpm_extract_tar_cb, &ectx);
    if (mst != UTILITY_MATTER_OK || ectx.extract_err != UTILITY_SUCCESS) {
        return (ectx.extract_err != UTILITY_SUCCESS) ? ectx.extract_err : UTILITY_ERROR;
    }
    return UTILITY_SUCCESS;
}
