/******************************************************************************
- Filename:    utility_tri_pkg_deb.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 Priority 1 Debian Backend:
               - Streaming Release + Packages stanza indexer -> pkginfo.bin &
                 autocomplete.bin (O(1) line framing via utility_stream)
               - Distro-blind .deb job batch resolver
               - 4-Gate Zero-Disk-Touch Primitive Unpack (Live-Root Latch ->
                 Arch Check -> SHA-256 -> Pre-Write In-Memory ELF e_machine &
                 Boundary Audit -> Jailed utility_exomatter Commit -> FHS/ld
                 Reconciliation -> installed_pkg.bin + installed_autocomplete.bin)
               - LIFO Manifest Uninstall (deb_remove_primitive)
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg_internal.h"
#include "utility_stream.h"
#include "utility_digestion.h"
#include "utility_darkmatter.h"
#include "utility_fluxmatter.h"
#include "utility_submatter.h"
#include "utility_exomatter.h"
#include "utility_rawmatter.h"
#include <ctype.h>
#include <time.h>

static void deb_copy_field(char *dst, size_t dst_sz, const char *src) {
    size_t len;
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src == ' ' || *src == '\t') {
        src++;
    }
    len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t')) {
        len--;
    }
    if (len >= dst_sz) {
        len = dst_sz - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int deb_append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    size_t len = strlen(src);
    if (len > cap - *pos - 1) {
        return -1;
    }
    memcpy(dst + *pos, src, len);
    *pos += len;
    dst[*pos] = '\0';
    return 0;
}

/* --- Streaming Debian Packages Stanza Parser --- */

typedef struct {
    utility_pkg_record_t *records;
    size_t                count;
    size_t                cap;
    utility_pkg_record_t  cur;
    int                   in_stanza;
    int                   oom;
} deb_stanza_parser_t;

static int deb_stanza_flush(deb_stanza_parser_t *p) {
    if (!p->in_stanza) {
        return 0;
    }
    p->in_stanza = 0;
    if (p->cur.name[0] == '\0') {
        memset(&p->cur, 0, sizeof(p->cur));
        return 0;
    }
    if (p->count == p->cap) {
        size_t new_cap = (p->cap == 0) ? 64 : (p->cap * 2);
        utility_pkg_record_t *nr;
        if (new_cap > 500000U) {
            p->oom = 1;
            return -1;
        }
        nr = (utility_pkg_record_t *)realloc(p->records, new_cap * sizeof(utility_pkg_record_t));
        if (!nr) {
            p->oom = 1;
            return -1;
        }
        p->records = nr;
        p->cap = new_cap;
    }
    p->records[p->count++] = p->cur;
    memset(&p->cur, 0, sizeof(p->cur));
    return 0;
}

static int deb_on_packages_line(const char *line, size_t len, void *ctx) {
    deb_stanza_parser_t *p = (deb_stanza_parser_t *)ctx;

    if (line == NULL && len == 0) {
        return deb_stanza_flush(p);
    }
    if (len == 0) {
        return deb_stanza_flush(p);
    }
    /* Ignore RFC 822 folded continuation lines */
    if (line[0] == ' ' || line[0] == '\t') {
        return 0;
    }

    p->in_stanza = 1;
    if (strncmp(line, "Package:", 8) == 0) {
        deb_copy_field(p->cur.name, sizeof(p->cur.name), line + 8);
    } else if (strncmp(line, "Version:", 8) == 0) {
        deb_copy_field(p->cur.version, sizeof(p->cur.version), line + 8);
    } else if (strncmp(line, "Architecture:", 13) == 0) {
        deb_copy_field(p->cur.arch, sizeof(p->cur.arch), line + 13);
    } else if (strncmp(line, "Filename:", 9) == 0) {
        deb_copy_field(p->cur.filename, sizeof(p->cur.filename), line + 9);
    } else if (strncmp(line, "SHA256:", 7) == 0) {
        deb_copy_field(p->cur.sha256, sizeof(p->cur.sha256), line + 7);
    } else if (strncmp(line, "Size:", 5) == 0) {
        const char *s = line + 5;
        uint64_t val = 0;
        while (*s == ' ' || *s == '\t') s++;
        while (*s >= '0' && *s <= '9') {
            val = val * 10U + (uint64_t)(*s - '0');
            s++;
        }
        p->cur.size = val;
    }
    return 0;
}

static utility_error_t deb_index_from_file(
    const utility_tri_cfg_t *cfg,
    const char *packages_path,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    deb_stanza_parser_t parser;
    utility_line_sink_t line_sink;
    utility_decomp_sink_t decomp_sink;
    utility_decomp_codec_t codec;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t fd_ctx;
    int fd;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg || !packages_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    fd = open(packages_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }

    memset(&parser, 0, sizeof(parser));
    utility_line_sink_init(&line_sink, deb_on_packages_line, &parser);

    codec = utility_decomp_codec_from_name(packages_path);
    rc = utility_decomp_sink_init(
        &decomp_sink,
        codec,
        utility_line_sink_write,
        &line_sink,
        (uint64_t)(256UL * 1024UL * 1024UL)
    );
    if (rc != UTILITY_SUCCESS) {
        close(fd);
        return rc;
    }

    utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
    rc = utility_stream_pump_to_sink(&in_s, utility_decomp_sink_write, &decomp_sink, NULL);
    utility_rawmatter_close(&in_s);
    utility_decomp_sink_destroy(&decomp_sink);

    if (rc != UTILITY_SUCCESS || parser.oom) {
        free(parser.records);
        return parser.oom ? UTILITY_ERROR_MEMORY_ALLOCATION : rc;
    }

    rc = utility_tri_pkg_write_binary_stores(&paths, parser.records, parser.count);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)parser.count;
    }
    free(parser.records);
    return rc;
}

static utility_error_t deb_sync_index(
    const utility_tri_cfg_t *cfg,
    utility_progress_fn progress_cb,
    void *progress_ctx,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    utility_net_session_t *session;
    char pkg_url[UTILITY_CFG_URL_MAX];
    char mirror_clean[UTILITY_CFG_URL_MAX];
    size_t mlen;
    deb_stanza_parser_t parser;
    utility_line_sink_t line_sink;
    utility_decomp_sink_t decomp_sink;
    utility_net_req_t req;
    utility_net_resp_t resp;
    utility_error_t rc;
    int try_idx;
    static const char *const suffixes[2] = { "Packages", "Packages.gz" };

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    mlen = strlen(cfg->mirror_url);
    while (mlen > 1 && cfg->mirror_url[mlen - 1] == '/') {
        mlen--;
    }
    if (mlen >= sizeof(mirror_clean)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(mirror_clean, cfg->mirror_url, mlen);
    mirror_clean[mlen] = '\0';

    session = utility_net_session_create(cfg, UTILITY_PROTO_AUTO);
    if (!session) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }

    rc = UTILITY_ERR_NET;
    for (try_idx = 0; try_idx < 2; try_idx++) {
        utility_decomp_codec_t codec = (try_idx == 1) ? UTILITY_CODEC_GZIP : UTILITY_CODEC_RAW;

        {
            size_t upos = 0;
            pkg_url[0] = '\0';
            if (deb_append_str(pkg_url, sizeof(pkg_url), &upos, mirror_clean) != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, "/dists/") != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, cfg->suite) != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, "/") != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, cfg->component) != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, "/binary-") != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, cfg->arch) != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, "/") != 0 ||
                deb_append_str(pkg_url, sizeof(pkg_url), &upos, suffixes[try_idx]) != 0) {
                utility_net_session_destroy(session);
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
        }

        memset(&parser, 0, sizeof(parser));
        utility_line_sink_init(&line_sink, deb_on_packages_line, &parser);
        rc = utility_decomp_sink_init(
            &decomp_sink,
            codec,
            utility_line_sink_write,
            &line_sink,
            (uint64_t)(256UL * 1024UL * 1024UL)
        );
        if (rc != UTILITY_SUCCESS) {
            continue;
        }

        memset(&req, 0, sizeof(req));
        req.method = "GET";
        req.url = pkg_url;
        req.body_sink = utility_decomp_sink_write;
        req.body_sink_ctx = &decomp_sink;
        req.progress_cb = progress_cb;
        req.progress_ctx = progress_ctx;

        rc = utility_net_execute(session, &req, &resp);
        utility_decomp_sink_destroy(&decomp_sink);

        if (rc == UTILITY_SUCCESS && resp.status_code == 200 && !parser.oom) {
            rc = utility_tri_pkg_write_binary_stores(&paths, parser.records, parser.count);
            if (rc == UTILITY_SUCCESS && out_pkg_count) {
                *out_pkg_count = (uint32_t)parser.count;
            }
            free(parser.records);
            utility_net_session_destroy(session);
            return rc;
        }
        free(parser.records);
    }

    utility_net_session_destroy(session);
    return rc != UTILITY_SUCCESS ? rc : UTILITY_ERR_NET;
}

static utility_error_t deb_build_download_jobs(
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
    char mirror_clean[UTILITY_CFG_URL_MAX];
    size_t mlen;
    size_t i;
    size_t built = 0;
    utility_error_t rc;

    if (out_job_count) *out_job_count = 0;
    if (!cfg || !pkg_names || !out_jobs || !url_bufs || !dest_bufs || !sha_bufs) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    rc = utility_tri_pkg_mkdir_p(paths.cache_dir, 0755);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    mlen = strlen(cfg->mirror_url);
    while (mlen > 1 && cfg->mirror_url[mlen - 1] == '/') {
        mlen--;
    }
    if (mlen >= sizeof(mirror_clean)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(mirror_clean, cfg->mirror_url, mlen);
    mirror_clean[mlen] = '\0';

    for (i = 0; i < pkg_count; i++) {
        utility_pkg_record_t rec;
        const char *base_name;

        rc = utility_pkginfo_lookup(paths.pkginfo_bin, pkg_names[i], &rec);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        if (rec.filename[0] == '\0' || strstr(rec.filename, "..") != NULL) {
            return UTILITY_ERROR_INVALID_INPUT;
        }

        {
            size_t upos = 0;
            size_t dpos = 0;
            url_bufs[built][0] = '\0';
            dest_bufs[built][0] = '\0';
            if (deb_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, mirror_clean) != 0 ||
                deb_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, "/") != 0 ||
                deb_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, rec.filename) != 0) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }

            base_name = strrchr(rec.filename, '/');
            base_name = base_name ? (base_name + 1) : rec.filename;
            if (deb_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, paths.cache_dir) != 0 ||
                deb_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, "/") != 0 ||
                deb_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, base_name) != 0) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
        }

        memcpy(sha_bufs[built], rec.sha256, 65);

        memset(&out_jobs[built], 0, sizeof(out_jobs[built]));
        out_jobs[built].url = url_bufs[built];
        out_jobs[built].dest_path = dest_bufs[built];
        out_jobs[built].expected_sha256 = (sha_bufs[built][0] != '\0') ? sha_bufs[built] : NULL;
        out_jobs[built].expected_size = rec.size;
        built++;
    }

    if (out_job_count) {
        *out_job_count = built;
    }
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * Gate 4A: ZERO-DISK-TOUCH Pre-Write In-Memory .deb Stream Audit
 * Inspects control Architecture:, every path/symlink boundary, and the first
 * 64 bytes of every regular file for ELF e_machine BEFORE creating any file!
 * Also records extracted file entries so Gate 4B can emit files.list for LIFO
 * uninstall without re-scanning the archive.
 * ========================================================================== */

typedef struct {
    char *path;
    int   is_dir;
} deb_manifest_entry_t;

typedef struct {
    const char           *expected_arch;
    const char           *target_root;
    int                   saw_debian_binary;
    int                   saw_control;
    int                   saw_data;
    char                  pkg_name[UTILITY_PKG_NAME_MAX];
    char                  pkg_version[UTILITY_PKG_VER_MAX];
    char                  ctrl_arch[UTILITY_PKG_ARCH_MAX];
    deb_manifest_entry_t *manifest;
    size_t                manifest_count;
    size_t                manifest_cap;
    utility_error_t       audit_err;
} deb_prewrite_audit_ctx_t;

static void deb_audit_free_manifest(deb_prewrite_audit_ctx_t *actx) {
    size_t i;
    if (!actx || !actx->manifest) return;
    for (i = 0; i < actx->manifest_count; i++) {
        free(actx->manifest[i].path);
    }
    free(actx->manifest);
    actx->manifest = NULL;
    actx->manifest_count = 0;
    actx->manifest_cap = 0;
}

static int deb_audit_record_entry(deb_prewrite_audit_ctx_t *actx, const char *path, int is_dir) {
    const char *p = path;
    size_t len;
    char *dup;

    if (!actx || !path) return 0;
    while (p[0] == '.' && p[1] == '/') p += 2;
    while (*p == '/') p++;
    len = strlen(p);
    while (len > 0 && p[len - 1] == '/') len--;
    if (len == 0) {
        return 0;
    }

    if (actx->manifest_count == actx->manifest_cap) {
        size_t ncap = (actx->manifest_cap == 0) ? 32 : (actx->manifest_cap * 2);
        deb_manifest_entry_t *nm = (deb_manifest_entry_t *)realloc(
            actx->manifest, ncap * sizeof(deb_manifest_entry_t)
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

static int deb_path_is_jailed(const char *path, const char *linkname) {
    if (!path) {
        return 0;
    }
    if (strcmp(path, "..") == 0 || strncmp(path, "../", 3) == 0 ||
        strstr(path, "/../") != NULL) {
        return 0;
    }
    {
        size_t plen = strlen(path);
        if (plen >= 3 && strcmp(path + plen - 3, "/..") == 0) {
            return 0;
        }
    }
    if (linkname && linkname[0] != '\0') {
        if (strcmp(linkname, "..") == 0 || strncmp(linkname, "../", 3) == 0 ||
            strstr(linkname, "/../") != NULL) {
            return 0;
        }
    }
    return 1;
}

static void deb_parse_control_fields(deb_prewrite_audit_ctx_t *actx, const char *buf, size_t len) {
    size_t i = 0;

    while (i < len) {
        size_t start = i;
        char line[512];
        size_t llen;
        while (i < len && buf[i] != '\n') {
            i++;
        }
        llen = i - start;
        if (i < len && buf[i] == '\n') {
            i++;
        }
        if (llen > 0 && buf[start + llen - 1] == '\r') {
            llen--;
        }
        if (llen >= sizeof(line)) {
            llen = sizeof(line) - 1;
        }
        memcpy(line, buf + start, llen);
        line[llen] = '\0';

        if (llen >= 8 && strncmp(line, "Package:", 8) == 0) {
            deb_copy_field(actx->pkg_name, sizeof(actx->pkg_name), line + 8);
        } else if (llen >= 8 && strncmp(line, "Version:", 8) == 0) {
            deb_copy_field(actx->pkg_version, sizeof(actx->pkg_version), line + 8);
        } else if (llen >= 13 && strncmp(line, "Architecture:", 13) == 0) {
            deb_copy_field(actx->ctrl_arch, sizeof(actx->ctrl_arch), line + 13);
        }
    }
}

static utility_matter_status_t audit_control_tar_cb(
    const utility_entry_t *entry,
    utility_stream_t *payload_stream,
    void *user_ctx
) {
    deb_prewrite_audit_ctx_t *actx = (deb_prewrite_audit_ctx_t *)user_ctx;

    if (!entry) {
        return UTILITY_MATTER_ERR_INVAL;
    }
    if (!deb_path_is_jailed(entry->path, entry->linkname)) {
        actx->audit_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }
    if (entry->type == UTILITY_ENTRY_REG && payload_stream &&
        (strcmp(entry->path, "control") == 0 || strcmp(entry->path, "./control") == 0)) {
        char ctrl_buf[8192];
        size_t total = 0;
        size_t want = (entry->size < (uint64_t)(sizeof(ctrl_buf) - 1))
                          ? (size_t)entry->size
                          : (sizeof(ctrl_buf) - 1);
        while (total < want) {
            size_t got = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                payload_stream, ctrl_buf + total, want - total, &got
            );
            if (st != UTILITY_MATTER_OK) {
                actx->audit_err = UTILITY_ERROR;
                return st;
            }
            if (got == 0) {
                break;
            }
            total += got;
        }
        ctrl_buf[total] = '\0';
        deb_parse_control_fields(actx, ctrl_buf, total);

        if (actx->ctrl_arch[0] != '\0' && strcmp(actx->ctrl_arch, "all") != 0) {
            const char *norm_pkg = utility_tri_pkg_norm_arch(actx->ctrl_arch);
            const char *norm_exp = utility_tri_pkg_norm_arch(actx->expected_arch);
            if (strcmp(norm_pkg, norm_exp) != 0) {
                actx->audit_err = UTILITY_ERR_ARCH_MISMATCH;
                return UTILITY_MATTER_ERR_FORMAT;
            }
        }
    }
    return UTILITY_MATTER_OK;
}

static utility_matter_status_t audit_data_tar_cb(
    const utility_entry_t *entry,
    utility_stream_t *payload_stream,
    void *user_ctx
) {
    deb_prewrite_audit_ctx_t *actx = (deb_prewrite_audit_ctx_t *)user_ctx;

    if (!entry) {
        return UTILITY_MATTER_ERR_INVAL;
    }
    /* Path & symlink jail check BEFORE any extraction touches disk */
    if (!deb_path_is_jailed(entry->path, entry->linkname)) {
        actx->audit_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    /* Record manifest entry for LIFO uninstall tracking */
    if (deb_audit_record_entry(actx, entry->path, (entry->type == UTILITY_ENTRY_DIR) ? 1 : 0) != 0) {
        actx->audit_err = UTILITY_ERROR_MEMORY_ALLOCATION;
        return UTILITY_MATTER_ERR_NOMEM;
    }

    /* Inspect first 64 bytes of every regular file in stack buffer for ELF e_machine */
    if (entry->type == UTILITY_ENTRY_REG && payload_stream && entry->size >= 20) {
        unsigned char elf_hdr[64];
        size_t got = 0;
        size_t want = (entry->size < 64U) ? (size_t)entry->size : 64U;
        utility_matter_status_t st;

        while (got < want) {
            size_t chunk = 0;
            st = utility_rawmatter_read(payload_stream, elf_hdr + got, want - got, &chunk);
            if (st != UTILITY_MATTER_OK) {
                actx->audit_err = UTILITY_ERROR;
                return st;
            }
            if (chunk == 0) {
                break;
            }
            got += chunk;
        }

        if (utility_tri_pkg_check_elf_arch(elf_hdr, got, actx->expected_arch) != UTILITY_SUCCESS) {
            actx->audit_err = UTILITY_ERR_ARCH_MISMATCH;
            return UTILITY_MATTER_ERR_FORMAT;
        }
    }

    return UTILITY_MATTER_OK;
}

static utility_matter_status_t audit_deb_member_cb(
    const utility_ar_member_t *member,
    utility_stream_t *member_stream,
    void *user_ctx
) {
    deb_prewrite_audit_ctx_t *actx = (deb_prewrite_audit_ctx_t *)user_ctx;
    utility_flux_opts_t fopts;
    utility_stream_t dec_stream;
    utility_tar_opts_t topts;
    utility_matter_status_t st;

    if (!member || !member_stream || !actx) {
        return UTILITY_MATTER_ERR_INVAL;
    }

    if (strcmp(member->name, "debian-binary") == 0) {
        char ver[32];
        size_t got = 0;
        memset(ver, 0, sizeof(ver));
        st = utility_rawmatter_read(member_stream, ver, sizeof(ver) - 1, &got);
        if (st != UTILITY_MATTER_OK || got < 3 || strncmp(ver, "2.0", 3) != 0) {
            actx->audit_err = UTILITY_ERR_PROTOCOL;
            return UTILITY_MATTER_ERR_FORMAT;
        }
        actx->saw_debian_binary = 1;
        return UTILITY_MATTER_OK;
    }

    if (strncmp(member->name, "control.tar", 11) == 0 ||
        strncmp(member->name, "data.tar", 8) == 0) {
        int is_control = (strncmp(member->name, "control.tar", 11) == 0);

        fopts.fmt = utility_fluxmatter_format_from_name(member->name);
        fopts.max_out_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
        st = utility_fluxmatter_open_decompress(member_stream, &fopts, &dec_stream);
        if (st != UTILITY_MATTER_OK) {
            actx->audit_err = UTILITY_ERR_PROTOCOL;
            return st;
        }

        memset(&topts, 0, sizeof(topts));
        topts.sysroot = actx->target_root;
        topts.max_total_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
        topts.strip_leading_dot = 1;

        if (is_control) {
            actx->saw_control = 1;
            st = utility_submatter_iterate(&dec_stream, &topts, audit_control_tar_cb, actx);
        } else {
            actx->saw_data = 1;
            st = utility_submatter_iterate(&dec_stream, &topts, audit_data_tar_cb, actx);
        }
        utility_rawmatter_close(&dec_stream);
        return st;
    }

    return UTILITY_MATTER_OK;
}

static utility_error_t deb_install_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_path,
    const char *expected_sha256,
    const char *expected_arch
) {
    int is_live_root = 0;
    const char *eff_arch;
    utility_repo_paths_t paths;
    utility_error_t rc;
    int fd;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t fd_ctx;
    deb_prewrite_audit_ctx_t actx;
    utility_matter_status_t mst;
    utility_deb_extract_opts_t eopts;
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

    /* GATE 2: Normalize expected architecture */
    eff_arch = utility_tri_pkg_norm_arch(
        (expected_arch && expected_arch[0] != '\0') ? expected_arch : cfg->arch
    );

    /* GATE 3: Full SHA-256 Digest + EOF Flush Verification */
    if (expected_sha256 && expected_sha256[0] != '\0') {
        utility_sha256_sink_t hs;
        fd = open(pkg_path, O_RDONLY);
        if (fd < 0) {
            return UTILITY_ERROR;
        }
        utility_sha256_sink_init(&hs, NULL, NULL, expected_sha256);
        utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
        rc = utility_stream_pump_to_sink(&in_s, utility_sha256_sink_write, &hs, NULL);
        utility_rawmatter_close(&in_s);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }

    /* GATE 4A: PRE-WRITE IN-MEMORY STREAM AUDIT (ZERO FILES TOUCHED IN target_root!) */
    fd = open(pkg_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    memset(&actx, 0, sizeof(actx));
    actx.expected_arch = eff_arch;
    actx.target_root = cfg->target_root;
    actx.audit_err = UTILITY_SUCCESS;

    utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
    mst = utility_darkmatter_iterate(&in_s, audit_deb_member_cb, &actx);
    utility_rawmatter_close(&in_s);

    if (actx.audit_err != UTILITY_SUCCESS) {
        rc = actx.audit_err;
        deb_audit_free_manifest(&actx);
        return rc;
    }
    if (mst != UTILITY_MATTER_OK || !actx.saw_debian_binary || !actx.saw_control || !actx.saw_data) {
        deb_audit_free_manifest(&actx);
        return UTILITY_ERR_PROTOCOL;
    }

    /* GATE 4B: 100% Verified -> Jailed Extraction into target_root + installed/<pkg> */
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        deb_audit_free_manifest(&actx);
        return rc;
    }
    rc = utility_tri_pkg_mkdir_p(cfg->target_root, 0755);
    if (rc != UTILITY_SUCCESS) {
        deb_audit_free_manifest(&actx);
        return rc;
    }

    ctrl_dir[0] = '\0';
    manifest_path[0] = '\0';
    if (actx.pkg_name[0] != '\0' && strstr(actx.pkg_name, "..") == NULL &&
        strchr(actx.pkg_name, '/') == NULL) {
        size_t cpos = 0;
        if (deb_append_str(ctrl_dir, sizeof(ctrl_dir), &cpos, paths.installed_dir) == 0 &&
            deb_append_str(ctrl_dir, sizeof(ctrl_dir), &cpos, "/") == 0 &&
            deb_append_str(ctrl_dir, sizeof(ctrl_dir), &cpos, actx.pkg_name) == 0) {
            (void)utility_tri_pkg_mkdir_p(ctrl_dir, 0755);
        } else {
            ctrl_dir[0] = '\0';
        }
    }

    memset(&eopts, 0, sizeof(eopts));
    eopts.sysroot = cfg->target_root;
    eopts.control_out_dir = NULL;
    eopts.data_out_dir = cfg->target_root;
    eopts.max_total_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    eopts.preserve_owners = is_live_root ? 1 : 0;

    mst = utility_exomatter_extract_deb(pkg_path, &eopts);
    if (mst != UTILITY_MATTER_OK) {
        deb_audit_free_manifest(&actx);
        return UTILITY_ERROR;
    }

    /* Reconcile FHS & dynamic linker symlinks inside sysroot (non-fatal if no ld present) */
    (void)utility_tri_pkg_reconcile_fhs_ld(cfg->target_root, eff_arch);

    if (ctrl_dir[0] != '\0') {
        utility_deb_extract_opts_t ctrl_opts;
        size_t mpos = 0;
        FILE *mfp;
        size_t i;
        utility_installed_record_t irec;

        memset(&ctrl_opts, 0, sizeof(ctrl_opts));
        ctrl_opts.sysroot = paths.installed_dir;
        ctrl_opts.control_out_dir = ctrl_dir;
        ctrl_opts.data_out_dir = NULL;
        ctrl_opts.max_total_bytes = (uint64_t)(16UL * 1024UL * 1024UL);
        ctrl_opts.preserve_owners = 0;

        mst = utility_exomatter_extract_deb(pkg_path, &ctrl_opts);
        if (mst != UTILITY_MATTER_OK) {
            deb_audit_free_manifest(&actx);
            return UTILITY_ERROR;
        }

        /* Emit files.list manifest for LIFO uninstall */
        if (deb_append_str(manifest_path, sizeof(manifest_path), &mpos, ctrl_dir) == 0 &&
            deb_append_str(manifest_path, sizeof(manifest_path), &mpos, "/files.list") == 0) {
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

        /* Record package into binary-neutral installed_pkg.bin & installed_autocomplete.bin */
        memset(&irec, 0, sizeof(irec));
        deb_copy_field(irec.name, sizeof(irec.name), actx.pkg_name);
        deb_copy_field(irec.version, sizeof(irec.version),
                       actx.pkg_version[0] ? actx.pkg_version : "0");
        deb_copy_field(irec.arch, sizeof(irec.arch),
                       actx.ctrl_arch[0] ? actx.ctrl_arch : eff_arch);
        deb_copy_field(irec.manifest, sizeof(irec.manifest), manifest_path);
        irec.install_time = (uint64_t)time(NULL);
        irec.file_count = (uint32_t)actx.manifest_count;
        irec.flags = 0U;

        rc = utility_tri_pkg_record_installed(&paths, &irec);
        deb_audit_free_manifest(&actx);
        return rc;
    }

    deb_audit_free_manifest(&actx);
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * LIFO Manifest Uninstall Primitive (deb_remove_primitive)
 * ========================================================================== */

static utility_error_t deb_remove_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_name
) {
    int is_live_root = 0;
    utility_repo_paths_t paths;
    utility_installed_record_t irec;
    char ctrl_dir[UTILITY_CFG_PATH_MAX];
    char manifest_path[UTILITY_CFG_PATH_MAX];
    char line[UTILITY_CFG_PATH_MAX + 16];
    char **file_entries = NULL;
    char **dir_entries = NULL;
    size_t file_count = 0;
    size_t dir_count = 0;
    size_t file_cap = 0;
    size_t dir_cap = 0;
    size_t i;
    FILE *fp;
    utility_error_t rc;

    if (!cfg || !pkg_name || pkg_name[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (strchr(pkg_name, '/') != NULL || strstr(pkg_name, "..") != NULL) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    /* GATE 1: Hard Live-Root "/" Double-Latch */
    rc = utility_tri_cfg_check_live_root(cfg, &is_live_root);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    /* Verify package is recorded in installed_pkg.bin */
    rc = utility_installed_pkg_lookup(paths.installed_pkg_bin, pkg_name, &irec);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    {
        size_t pos = 0;
        ctrl_dir[0] = '\0';
        if (deb_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, paths.installed_dir) != 0 ||
            deb_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, "/") != 0 ||
            deb_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, pkg_name) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        pos = 0;
        manifest_path[0] = '\0';
        if (deb_append_str(manifest_path, sizeof(manifest_path), &pos, ctrl_dir) != 0 ||
            deb_append_str(manifest_path, sizeof(manifest_path), &pos, "/files.list") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    fp = fopen(manifest_path, "r");
    if (fp) {
        while (fgets(line, (int)sizeof(line), fp) != NULL) {
            size_t len = strlen(line);
            int is_dir;
            const char *rel;
            char *dup;

            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                line[--len] = '\0';
            }
            if (len < 3 || (line[0] != 'F' && line[0] != 'D') || line[1] != ' ') {
                continue;
            }
            is_dir = (line[0] == 'D') ? 1 : 0;
            rel = line + 2;
            if (!deb_path_is_jailed(rel, NULL) || rel[0] == '/') {
                continue;
            }
            dup = (char *)malloc(strlen(rel) + 1U);
            if (!dup) {
                continue;
            }
            strcpy(dup, rel);
            if (is_dir) {
                if (dir_count == dir_cap) {
                    size_t ncap = (dir_cap == 0) ? 16 : (dir_cap * 2);
                    char **nd = (char **)realloc(dir_entries, ncap * sizeof(char *));
                    if (!nd) {
                        free(dup);
                        continue;
                    }
                    dir_entries = nd;
                    dir_cap = ncap;
                }
                dir_entries[dir_count++] = dup;
            } else {
                if (file_count == file_cap) {
                    size_t ncap = (file_cap == 0) ? 32 : (file_cap * 2);
                    char **nf = (char **)realloc(file_entries, ncap * sizeof(char *));
                    if (!nf) {
                        free(dup);
                        continue;
                    }
                    file_entries = nf;
                    file_cap = ncap;
                }
                file_entries[file_count++] = dup;
            }
        }
        fclose(fp);
    }

    /* LIFO unlink regular files & symlinks first */
    for (i = file_count; i > 0; i--) {
        char full[UTILITY_CFG_PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (deb_append_str(full, sizeof(full), &pos, cfg->target_root) == 0) {
            if (pos > 0 && full[pos - 1] != '/') {
                (void)deb_append_str(full, sizeof(full), &pos, "/");
            }
            if (deb_append_str(full, sizeof(full), &pos, file_entries[i - 1]) == 0) {
                (void)unlink(full);
            }
        }
        free(file_entries[i - 1]);
    }
    free(file_entries);

    /* LIFO rmdir directories (empty dirs only; shared FHS dirs remain intact) */
    for (i = dir_count; i > 0; i--) {
        char full[UTILITY_CFG_PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (deb_append_str(full, sizeof(full), &pos, cfg->target_root) == 0) {
            if (pos > 0 && full[pos - 1] != '/') {
                (void)deb_append_str(full, sizeof(full), &pos, "/");
            }
            if (deb_append_str(full, sizeof(full), &pos, dir_entries[i - 1]) == 0) {
                (void)rmdir(full);
            }
        }
        free(dir_entries[i - 1]);
    }
    free(dir_entries);

    /* Clean up package control metadata directory */
    (void)unlink(manifest_path);
    {
        char ctrl_file[UTILITY_CFG_PATH_MAX];
        size_t pos = 0;
        ctrl_file[0] = '\0';
        if (deb_append_str(ctrl_file, sizeof(ctrl_file), &pos, ctrl_dir) == 0 &&
            deb_append_str(ctrl_file, sizeof(ctrl_file), &pos, "/control") == 0) {
            (void)unlink(ctrl_file);
        }
    }
    (void)rmdir(ctrl_dir);

    /* Remove from binary-neutral installed_pkg.bin & installed_autocomplete.bin */
    return utility_tri_pkg_remove_installed(&paths, pkg_name);
}

/* Read-only host dpkg status import into target root hybrid binary DB */
static utility_error_t deb_sync_host(
    const utility_tri_cfg_t *cfg,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    utility_installed_record_t *recs = NULL;
    size_t count = 0;
    size_t cap = 0;
    FILE *fp;
    char line[4096];
    char cur_name[UTILITY_PKG_NAME_MAX];
    char cur_ver[UTILITY_PKG_VER_MAX];
    char cur_arch[UTILITY_PKG_ARCH_MAX];
    int cur_installed = 0;
    uint64_t now_ts;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0U;
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_DEBIAN, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    now_ts = (uint64_t)time(NULL);
    cur_name[0] = '\0';
    cur_ver[0] = '\0';
    cur_arch[0] = '\0';

    /* Strictly read-only parse of host /var/lib/dpkg/status (never mutates dpkg) */
    fp = fopen("/var/lib/dpkg/status", "r");
    if (fp) {
        for (;;) {
            int got_line = (fgets(line, (int)sizeof(line), fp) != NULL);
            size_t len = 0;
            if (got_line) {
                len = strlen(line);
                while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
                    line[--len] = '\0';
                }
            }
            if (!got_line || len == 0) {
                if (cur_installed && cur_name[0] != '\0') {
                    utility_installed_record_t irec;
                    memset(&irec, 0, sizeof(irec));
                    deb_copy_field(irec.name, sizeof(irec.name), cur_name);
                    deb_copy_field(irec.version, sizeof(irec.version),
                                   cur_ver[0] ? cur_ver : "0");
                    deb_copy_field(irec.arch, sizeof(irec.arch),
                                   cur_arch[0] ? cur_arch : cfg->arch);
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
                            fclose(fp);
                            return UTILITY_ERROR_MEMORY_ALLOCATION;
                        }
                        recs = nr;
                        cap = ncap;
                    }
                    recs[count++] = irec;
                }
                cur_name[0] = '\0';
                cur_ver[0] = '\0';
                cur_arch[0] = '\0';
                cur_installed = 0;
                if (!got_line) break;
                continue;
            }
            if (strncmp(line, "Package:", 8) == 0) {
                deb_copy_field(cur_name, sizeof(cur_name), line + 8);
            } else if (strncmp(line, "Status:", 7) == 0) {
                if (strstr(line + 7, "installed") != NULL) {
                    cur_installed = 1;
                }
            } else if (strncmp(line, "Version:", 8) == 0) {
                deb_copy_field(cur_ver, sizeof(cur_ver), line + 8);
            } else if (strncmp(line, "Architecture:", 13) == 0) {
                deb_copy_field(cur_arch, sizeof(cur_arch), line + 13);
            }
        }
        fclose(fp);
    }

    rc = utility_tri_pkg_record_installed_batch(&paths, recs, count);
    free(recs);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)count;
    }
    return rc;
}

const utility_tri_repo_ops_t g_utility_tri_deb_ops = {
    UTILITY_DISTRO_DEBIAN,
    "debian",
    deb_sync_index,
    deb_index_from_file,
    deb_build_download_jobs,
    deb_install_primitive,
    deb_remove_primitive,
    deb_sync_host
};

/* --- Preserved Legacy Debian Helpers (pure C89, zero external logging) --- */

utility_error_t utility_tri_pkg_deb_inspect(const char *filepath) {
    deb_prewrite_audit_ctx_t actx;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t fd_ctx;
    int fd;
    utility_matter_status_t mst;

    if (!filepath) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    memset(&actx, 0, sizeof(actx));
    actx.expected_arch = "amd64";
    actx.target_root = "/tmp";
    actx.audit_err = UTILITY_SUCCESS;
    utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
    mst = utility_darkmatter_iterate(&in_s, audit_deb_member_cb, &actx);
    utility_rawmatter_close(&in_s);
    deb_audit_free_manifest(&actx);
    if (mst != UTILITY_MATTER_OK && actx.audit_err != UTILITY_ERR_ARCH_MISMATCH) {
        return UTILITY_ERROR;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_deb_extract(const char *filepath, const char *dest_dir) {
    utility_tri_cfg_t cfg;
    if (!filepath || !dest_dir) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    utility_tri_cfg_init(&cfg);
    if (utility_tri_cfg_set_kv(&cfg, "target_root", dest_dir, NULL) != UTILITY_SUCCESS) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    return deb_install_primitive(&cfg, filepath, NULL, NULL);
}

static int deb_char_order(int c) {
    if (c == '~') return -1;
    if (c == '\0' || isdigit(c)) return 0;
    if (isalpha(c)) return c;
    return c + 256;
}

static int deb_vercmp_part(const char *a, const char *b) {
    if (!a) a = "";
    if (!b) b = "";

    while (*a != '\0' || *b != '\0') {
        int first_diff = 0;

        while ((*a != '\0' && !isdigit((unsigned char)*a)) ||
               (*b != '\0' && !isdigit((unsigned char)*b))) {
            int ac = deb_char_order((unsigned char)*a);
            int bc = deb_char_order((unsigned char)*b);
            if (ac != bc) {
                return (ac < bc) ? -1 : 1;
            }
            if (*a != '\0') a++;
            if (*b != '\0') b++;
        }

        while (*a == '0') a++;
        while (*b == '0') b++;

        while (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            if (first_diff == 0) {
                first_diff = (int)(unsigned char)*a - (int)(unsigned char)*b;
            }
            a++;
            b++;
        }
        if (isdigit((unsigned char)*a)) return 1;
        if (isdigit((unsigned char)*b)) return -1;
        if (first_diff != 0) return (first_diff < 0) ? -1 : 1;
    }
    return 0;
}

static void deb_split_version(
    const char *v,
    uint64_t *out_epoch,
    char *out_up,
    size_t up_sz,
    char *out_rev,
    size_t rev_sz
) {
    const char *p = v ? v : "";
    const char *colon;
    const char *dash;
    size_t ulen;

    *out_epoch = 0U;
    out_up[0] = '\0';
    out_rev[0] = '\0';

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
            uint64_t ep = 0U;
            q = p;
            while (q < colon) {
                ep = ep * 10U + (uint64_t)(unsigned char)(*q - '0');
                q++;
            }
            *out_epoch = ep;
            p = colon + 1;
        }
    }

    dash = strrchr(p, '-');
    if (dash) {
        ulen = (size_t)(dash - p);
        if (ulen >= up_sz) ulen = up_sz - 1U;
        memcpy(out_up, p, ulen);
        out_up[ulen] = '\0';
        deb_copy_field(out_rev, rev_sz, dash + 1);
    } else {
        deb_copy_field(out_up, up_sz, p);
    }
}

int utility_tri_pkg_deb_vercmp(const char *a, const char *b) {
    uint64_t e1 = 0U;
    uint64_t e2 = 0U;
    char up1[UTILITY_PKG_VER_MAX];
    char up2[UTILITY_PKG_VER_MAX];
    char rev1[UTILITY_PKG_VER_MAX];
    char rev2[UTILITY_PKG_VER_MAX];
    int cmp;

    deb_split_version(a, &e1, up1, sizeof(up1), rev1, sizeof(rev1));
    deb_split_version(b, &e2, up2, sizeof(up2), rev2, sizeof(rev2));

    if (e1 != e2) {
        return (e1 < e2) ? -1 : 1;
    }
    cmp = deb_vercmp_part(up1, up2);
    if (cmp != 0) {
        return cmp;
    }
    return deb_vercmp_part(rev1, rev2);
}
