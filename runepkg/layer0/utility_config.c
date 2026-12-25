/******************************************************************************
- Filename:    utility_config.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 pure C89 key=value configuration loader, dynamic path
               expansion (~, ${VAR}, ${pwd}), sysroot DB re-anchoring,
               upper-layer inheritance overlay, and "/" live-root latch.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_config.h"
#include <ctype.h>
#include <limits.h>

static void cfg_copy_str(char *dst, size_t dst_sz, const char *src) {
    size_t len;
    if (!dst || dst_sz == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    len = strlen(src);
    if (len >= dst_sz) {
        len = dst_sz - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int cfg_join_path(char *dst, size_t dst_sz, const char *base, const char *leaf) {
    size_t blen;
    size_t llen;
    int need_slash;

    if (!dst || dst_sz == 0 || !base || !leaf) {
        return -1;
    }
    blen = strlen(base);
    while (blen > 1 && base[blen - 1] == '/') {
        blen--;
    }
    while (*leaf == '/') {
        leaf++;
    }
    llen = strlen(leaf);
    need_slash = (blen > 0 && base[blen - 1] != '/') ? 1 : 0;
    if (blen + (size_t)need_slash + llen + 1 > dst_sz) {
        return -1;
    }
    memcpy(dst, base, blen);
    if (need_slash) {
        dst[blen] = '/';
        memcpy(dst + blen + 1, leaf, llen);
        dst[blen + 1 + llen] = '\0';
    } else {
        memcpy(dst + blen, leaf, llen);
        dst[blen + llen] = '\0';
    }
    return 0;
}

static char *cfg_trim_inplace(char *s) {
    char *end;
    if (!s) {
        return s;
    }
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
    return s;
}

static char *cfg_unquote_inplace(char *s) {
    size_t len;
    if (!s) {
        return s;
    }
    len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') ||
                     (s[0] == '\'' && s[len - 1] == '\''))) {
        s[len - 1] = '\0';
        return s + 1;
    }
    return s;
}

static int cfg_parse_bool(const char *val, int *out_bool) {
    if (!val || !out_bool) {
        return -1;
    }
    if (strcmp(val, "1") == 0 || strcmp(val, "true") == 0 ||
        strcmp(val, "TRUE") == 0 || strcmp(val, "yes") == 0 ||
        strcmp(val, "YES") == 0 || strcmp(val, "on") == 0) {
        *out_bool = 1;
        return 0;
    }
    if (strcmp(val, "0") == 0 || strcmp(val, "false") == 0 ||
        strcmp(val, "FALSE") == 0 || strcmp(val, "no") == 0 ||
        strcmp(val, "NO") == 0 || strcmp(val, "off") == 0) {
        *out_bool = 0;
        return 0;
    }
    return -1;
}

static int cfg_parse_int(const char *val, int min_v, int max_v, int *out_v) {
    char *endp = NULL;
    long parsed;

    if (!val || val[0] == '\0' || !out_v) {
        return -1;
    }
    errno = 0;
    parsed = strtol(val, &endp, 10);
    if (errno != 0 || endp == val || *endp != '\0') {
        return -1;
    }
    if (parsed < (long)min_v || parsed > (long)max_v) {
        return -1;
    }
    *out_v = (int)parsed;
    return 0;
}

static int cfg_check_safe_path_value(const char *val) {
    if (!val || val[0] == '\0') {
        return -1;
    }
    if (strlen(val) >= UTILITY_CFG_PATH_MAX) {
        return -1;
    }
    return 0;
}

static const char *cfg_default_triplet_for_arch(const char *arch) {
    if (!arch) {
        return "x86_64-linux-gnu";
    }
    if (strcmp(arch, "amd64") == 0 || strcmp(arch, "x86_64") == 0) {
        return "x86_64-linux-gnu";
    }
    if (strcmp(arch, "arm64") == 0 || strcmp(arch, "aarch64") == 0) {
        return "aarch64-linux-gnu";
    }
    if (strcmp(arch, "riscv64") == 0) {
        return "riscv64-linux-gnu";
    }
    if (strcmp(arch, "armhf") == 0 || strcmp(arch, "armv7hl") == 0) {
        return "arm-linux-gnueabihf";
    }
    if (strcmp(arch, "i386") == 0 || strcmp(arch, "i686") == 0) {
        return "i386-linux-gnu";
    }
    if (strcmp(arch, "ppc64el") == 0 || strcmp(arch, "ppc64le") == 0) {
        return "powerpc64le-linux-gnu";
    }
    if (strcmp(arch, "s390x") == 0) {
        return "s390x-linux-gnu";
    }
    if (strcmp(arch, "loong64") == 0 || strcmp(arch, "loongarch64") == 0) {
        return "loongarch64-linux-gnu";
    }
    return "x86_64-linux-gnu";
}

static const char *cfg_norm_arch_short(const char *arch) {
    if (!arch) {
        return "amd64";
    }
    if (strcmp(arch, "x86_64") == 0) {
        return "amd64";
    }
    if (strcmp(arch, "aarch64") == 0) {
        return "arm64";
    }
    if (strcmp(arch, "i686") == 0) {
        return "i386";
    }
    return arch;
}

/*
 * Pure C89 dynamic path expansion:
 *   1. Leading ~ or ~/ -> $HOME
 *   2. ${pwd}          -> getcwd()
 *   3. ${VAR}          -> getenv("VAR")
 * Strips trailing '/' unless the expanded path is "/".
 */
utility_error_t utility_tri_cfg_expand_path(
    const char *raw_path,
    char *out_buf,
    size_t out_sz
) {
    char tmp[UTILITY_CFG_PATH_MAX];
    size_t pos = 0;
    const char *p;

    if (!raw_path || !out_buf || out_sz == 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (raw_path[0] == '\0') {
        out_buf[0] = '\0';
        return UTILITY_SUCCESS;
    }

    p = raw_path;

    /* 1. Tilde expansion at start */
    if (p[0] == '~' && (p[1] == '/' || p[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home && home[0] != '\0') {
            size_t hlen = strlen(home);
            while (hlen > 1 && home[hlen - 1] == '/') {
                hlen--;
            }
            if (pos + hlen >= sizeof(tmp)) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
            memcpy(tmp + pos, home, hlen);
            pos += hlen;
            p++;
        }
    }

    /* 2. ${pwd} and ${VAR} expansion */
    while (*p != '\0') {
        if (p[0] == '$' && p[1] == '{') {
            const char *close_brace = strchr(p + 2, '}');
            if (close_brace && close_brace > p + 2) {
                char var_name[128];
                size_t vlen = (size_t)(close_brace - (p + 2));
                const char *repl = NULL;
                char cwd_buf[UTILITY_CFG_PATH_MAX];

                if (vlen >= sizeof(var_name)) {
                    return UTILITY_ERROR_BUFFER_OVERFLOW;
                }
                memcpy(var_name, p + 2, vlen);
                var_name[vlen] = '\0';

                if (strcmp(var_name, "pwd") == 0 || strcmp(var_name, "PWD") == 0) {
                    if (getcwd(cwd_buf, sizeof(cwd_buf)) != NULL) {
                        repl = cwd_buf;
                    } else {
                        repl = getenv("PWD");
                    }
                } else {
                    repl = getenv(var_name);
                }

                if (repl && repl[0] != '\0') {
                    size_t rlen = strlen(repl);
                    while (rlen > 1 && repl[rlen - 1] == '/') {
                        rlen--;
                    }
                    if (pos + rlen >= sizeof(tmp)) {
                        return UTILITY_ERROR_BUFFER_OVERFLOW;
                    }
                    memcpy(tmp + pos, repl, rlen);
                    pos += rlen;
                }
                p = close_brace + 1;
                continue;
            }
        }
        if (pos + 1 >= sizeof(tmp)) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        tmp[pos++] = *p++;
    }

    /* Strip trailing slash unless root "/" */
    while (pos > 1 && tmp[pos - 1] == '/') {
        pos--;
    }
    tmp[pos] = '\0';

    if (pos + 1 > out_sz) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(out_buf, tmp, pos + 1);
    return UTILITY_SUCCESS;
}

/*
 * Lexically normalize a POSIX path without requiring it to exist on disk.
 * Used as fallback if realpath() fails (e.g. sysroot not yet created).
 */
static int cfg_normalize_path_lexical(const char *in_path, char *out_buf, size_t out_sz) {
    char tmp[UTILITY_CFG_PATH_MAX];
    const char *seg_starts[256];
    size_t seg_lens[256];
    size_t depth = 0;
    size_t pos = 0;
    const char *p;
    size_t i;
    int is_abs;

    if (!in_path || in_path[0] == '\0' || !out_buf || out_sz < 2) {
        return -1;
    }
    is_abs = (in_path[0] == '/');
    p = in_path;

    while (*p != '\0') {
        const char *start;
        size_t len;

        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        len = (size_t)(p - start);
        if (len == 1 && start[0] == '.') {
            continue;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (depth > 0) {
                depth--;
            } else if (!is_abs) {
                return -1;
            }
            continue;
        }
        if (depth >= 256) {
            return -1;
        }
        seg_starts[depth] = start;
        seg_lens[depth] = len;
        depth++;
    }

    if (is_abs) {
        tmp[pos++] = '/';
    }
    for (i = 0; i < depth; i++) {
        if (i > 0) {
            if (pos + 1 >= sizeof(tmp)) {
                return -1;
            }
            tmp[pos++] = '/';
        }
        if (pos + seg_lens[i] >= sizeof(tmp)) {
            return -1;
        }
        memcpy(tmp + pos, seg_starts[i], seg_lens[i]);
        pos += seg_lens[i];
    }
    if (pos == 0) {
        tmp[pos++] = is_abs ? '/' : '.';
    }
    tmp[pos] = '\0';

    if (pos + 1 > out_sz) {
        return -1;
    }
    memcpy(out_buf, tmp, pos + 1);
    return 0;
}

/*
 * Parse a Debian-style repository line:
 *   deb <url> <suite> <component> [...]
 * Captures the first active deb line into mirror_url / suite / component.
 */
static void cfg_try_parse_deb_line(utility_tri_cfg_t *cfg, const char *trimmed) {
    char copy[1024];
    char *p;
    char *tok_url;
    char *tok_suite;
    char *tok_comp;

    if (!cfg || !trimmed || cfg->has_deb_repo_line) {
        return;
    }
    if (strncmp(trimmed, "deb ", 4) != 0 && strncmp(trimmed, "deb\t", 4) != 0) {
        return;
    }

    cfg_copy_str(copy, sizeof(copy), trimmed + 4);
    p = copy;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    /* Skip optional [arch=...] bracket option */
    if (*p == '[') {
        char *rb = strchr(p, ']');
        if (!rb) {
            return;
        }
        p = rb + 1;
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
    }

    tok_url = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '\0') {
        return;
    }
    *p++ = '\0';
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    tok_suite = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '\0') {
        return;
    }
    *p++ = '\0';
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    tok_comp = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    *p = '\0';

    if (tok_url[0] != '\0' && tok_suite[0] != '\0' && tok_comp[0] != '\0') {
        cfg_copy_str(cfg->mirror_url, sizeof(cfg->mirror_url), tok_url);
        cfg_copy_str(cfg->suite, sizeof(cfg->suite), tok_suite);
        cfg_copy_str(cfg->component, sizeof(cfg->component), tok_comp);
        cfg->has_deb_repo_line = 1;
    }
}

/*
 * Parse an RPM repository source line:
 *   rpm <base_url> [...]
 * Captures the first active rpm line into fedora_mirror_url.
 */
static void cfg_try_parse_rpm_line(utility_tri_cfg_t *cfg, const char *trimmed) {
    char copy[1024];
    char *p;
    char *tok_url;

    if (!cfg || !trimmed || cfg->has_rpm_repo_line) {
        return;
    }
    if (strncmp(trimmed, "rpm ", 4) != 0 && strncmp(trimmed, "rpm\t", 4) != 0) {
        return;
    }

    cfg_copy_str(copy, sizeof(copy), trimmed + 4);
    p = copy;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '[') {
        char *rb = strchr(p, ']');
        if (!rb) {
            return;
        }
        p = rb + 1;
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
    }
    tok_url = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    *p = '\0';

    if (tok_url[0] != '\0') {
        cfg_copy_str(cfg->fedora_mirror_url, sizeof(cfg->fedora_mirror_url), tok_url);
        cfg->has_rpm_repo_line = 1;
    }
}

static void cfg_try_parse_arch_line(utility_tri_cfg_t *cfg, const char *line) {
    char buf[1024];
    char *p;
    char *tok_url;
    char *tok_repo = NULL;

    if (!cfg || !line || cfg->has_arch_repo_line) {
        return;
    }
    cfg_copy_str(buf, sizeof(buf), line);
    p = buf;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '[') {
        char *rb = strchr(p, ']');
        if (!rb) {
            return;
        }
        p = rb + 1;
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
    }
    tok_url = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    if (*p != '\0') {
        *p++ = '\0';
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
        if (*p != '\0' && *p != '#') {
            tok_repo = p;
            while (*p != '\0' && !isspace((unsigned char)*p)) {
                p++;
            }
            *p = '\0';
        }
    }

    if (tok_url[0] != '\0') {
        cfg_copy_str(cfg->arch_mirror_url, sizeof(cfg->arch_mirror_url), tok_url);
        cfg->has_arch_repo_line = 1;
        if (tok_repo && tok_repo[0] != '\0') {
            cfg_copy_str(cfg->arch_repo_name, sizeof(cfg->arch_repo_name), tok_repo);
        }
    }
}

static utility_error_t cfg_parse_stream(
    utility_tri_cfg_t *cfg,
    FILE *fp,
    utility_cfg_extra_kv_fn extra_cb,
    void *extra_ctx
) {
    char line[2048];

    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        char *trimmed;
        char *eq;
        char *key;
        char *val;
        int recognized = 0;
        utility_error_t rc;

        trimmed = cfg_trim_inplace(line);
        if (trimmed[0] == '\0' || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }

        /* Handle repository source lines like 'deb http://...', 'rpm http://...', or 'arch http://...' */
        if (strncmp(trimmed, "deb ", 4) == 0 || strncmp(trimmed, "deb\t", 4) == 0) {
            cfg_try_parse_deb_line(cfg, trimmed);
            if (extra_cb) {
                if (extra_cb(trimmed, "", extra_ctx) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
            }
            continue;
        }
        if (strncmp(trimmed, "rpm ", 4) == 0 || strncmp(trimmed, "rpm\t", 4) == 0) {
            cfg_try_parse_rpm_line(cfg, trimmed);
            if (extra_cb) {
                if (extra_cb(trimmed, "", extra_ctx) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
            }
            continue;
        }
        if (strncmp(trimmed, "arch ", 5) == 0 || strncmp(trimmed, "arch\t", 5) == 0) {
            cfg_try_parse_arch_line(cfg, trimmed);
            if (extra_cb) {
                if (extra_cb(trimmed, "", extra_ctx) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
            }
            continue;
        }
        if (strncmp(trimmed, "deb-src ", 8) == 0 || strncmp(trimmed, "deb-src\t", 8) == 0) {
            if (extra_cb) {
                if (extra_cb(trimmed, "", extra_ctx) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
            }
            continue;
        }

        eq = strchr(trimmed, '=');
        if (!eq) {
            if (extra_cb) {
                if (extra_cb(trimmed, "", extra_ctx) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
            }
            continue;
        }

        *eq = '\0';
        key = cfg_trim_inplace(trimmed);
        val = cfg_unquote_inplace(cfg_trim_inplace(eq + 1));
        if (key[0] == '\0') {
            continue;
        }

        rc = utility_tri_cfg_set_kv(cfg, key, val, &recognized);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        if (!recognized && extra_cb) {
            if (extra_cb(key, val, extra_ctx) != 0) {
                return UTILITY_ERROR_INVALID_INPUT;
            }
        }
    }

    if (ferror(fp)) {
        return UTILITY_ERROR;
    }
    return UTILITY_SUCCESS;
}

void utility_tri_cfg_init(utility_tri_cfg_t *cfg) {
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg_copy_str(cfg->debian_dir, sizeof(cfg->debian_dir), UTILITY_DEFAULT_DEBIAN_DIR);
    cfg_copy_str(cfg->fedora_dir, sizeof(cfg->fedora_dir), UTILITY_DEFAULT_FEDORA_DIR);
    cfg_copy_str(cfg->arch_dir, sizeof(cfg->arch_dir), UTILITY_DEFAULT_ARCH_DIR);
    cfg_copy_str(cfg->target_root, sizeof(cfg->target_root), UTILITY_DEFAULT_TARGET_ROOT);
    cfg_copy_str(cfg->mirror_url, sizeof(cfg->mirror_url), UTILITY_DEFAULT_MIRROR_URL);
    cfg_copy_str(cfg->suite, sizeof(cfg->suite), UTILITY_DEFAULT_SUITE);
    cfg_copy_str(cfg->component, sizeof(cfg->component), UTILITY_DEFAULT_COMPONENT);
    cfg_copy_str(cfg->arch, sizeof(cfg->arch), UTILITY_DEFAULT_ARCH);
    cfg->max_threads = UTILITY_CFG_DEFAULT_THREADS;
    cfg->connect_timeout_ms = 15000;
    cfg->io_timeout_ms = 30000;
    cfg->allow_live_root = 0;
    cfg->loaded_base = 0;
    cfg->loaded_overlay = 0;

    cfg_copy_str(cfg->arch_utils_dir, sizeof(cfg->arch_utils_dir), UTILITY_DEFAULT_ARCH_UTILS_DIR);
    cfg_copy_str(cfg->download_dir, sizeof(cfg->download_dir), UTILITY_DEFAULT_DOWNLOAD_DIR);
    cfg_copy_str(cfg->control_dir, sizeof(cfg->control_dir), UTILITY_DEFAULT_CONTROL_DIR);
    cfg_copy_str(cfg->build_dir, sizeof(cfg->build_dir), UTILITY_DEFAULT_BUILD_DIR);
    cfg_copy_str(cfg->install_dir, sizeof(cfg->install_dir), UTILITY_DEFAULT_INSTALL_DIR);
    cfg_copy_str(cfg->arch_utils_db, sizeof(cfg->arch_utils_db), UTILITY_DEFAULT_ARCH_UTILS_DB);
    cfg_copy_str(cfg->target_sysroot, sizeof(cfg->target_sysroot), UTILITY_DEFAULT_TARGET_SYSROOT);
    cfg_copy_str(cfg->target_pkgs, sizeof(cfg->target_pkgs), UTILITY_DEFAULT_TARGET_PKGS);
    cfg_copy_str(cfg->target_arch, sizeof(cfg->target_arch), UTILITY_DEFAULT_TARGET_ARCH);
    cfg_copy_str(cfg->target_triplet, sizeof(cfg->target_triplet), UTILITY_DEFAULT_TARGET_TRIPLET);
    cfg->clean_up = 1;
    cfg->md5_checks = 1;
    cfg_copy_str(cfg->dpkg_host, sizeof(cfg->dpkg_host), "auto");
    cfg_copy_str(cfg->rpm_host, sizeof(cfg->rpm_host), "auto");
    cfg_copy_str(cfg->pacman_host, sizeof(cfg->pacman_host), "auto");
    cfg->gpg_check = 0;
    cfg_copy_str(cfg->fedora_mirror_url, sizeof(cfg->fedora_mirror_url), UTILITY_DEFAULT_FEDORA_MIRROR_URL);
    cfg_copy_str(cfg->arch_mirror_url, sizeof(cfg->arch_mirror_url), UTILITY_DEFAULT_ARCH_MIRROR_URL);
    cfg_copy_str(cfg->arch_repo_name, sizeof(cfg->arch_repo_name), UTILITY_DEFAULT_ARCH_REPO_NAME);
    cfg->explicit_debian_dir = 0;
    cfg->explicit_fedora_dir = 0;
    cfg->explicit_arch_dir = 0;
    cfg->has_deb_repo_line = 0;
    cfg->has_rpm_repo_line = 0;
    cfg->has_arch_repo_line = 0;
}

utility_error_t utility_tri_cfg_set_target_spec(
    utility_tri_cfg_t *cfg,
    const char *spec,
    int auto_mount_root
) {
    char arch_part[UTILITY_CFG_STR_MAX];
    char triplet_part[UTILITY_CFG_STR_MAX];
    const char *colon;
    const char *norm_arch;
    size_t alen;

    if (!cfg || !spec) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (spec[0] == '\0' || strlen(spec) >= UTILITY_CFG_STR_MAX) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    colon = strchr(spec, ':');
    if (colon) {
        alen = (size_t)(colon - spec);
        if (alen == 0 || alen >= sizeof(arch_part) || colon[1] == '\0') {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        memcpy(arch_part, spec, alen);
        arch_part[alen] = '\0';
        cfg_copy_str(triplet_part, sizeof(triplet_part), colon + 1);
    } else {
        cfg_copy_str(arch_part, sizeof(arch_part), spec);
        cfg_copy_str(triplet_part, sizeof(triplet_part), cfg_default_triplet_for_arch(arch_part));
    }

    norm_arch = cfg_norm_arch_short(arch_part);
    cfg_copy_str(cfg->arch, sizeof(cfg->arch), norm_arch);
    cfg_copy_str(cfg->target_triplet, sizeof(cfg->target_triplet), triplet_part);

    {
        size_t nlen = strlen(norm_arch);
        size_t tlen = strlen(triplet_part);
        if (nlen + 1U + tlen + 1U > sizeof(cfg->target_arch)) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        memcpy(cfg->target_arch, norm_arch, nlen);
        cfg->target_arch[nlen] = ':';
        memcpy(cfg->target_arch + nlen + 1U, triplet_part, tlen + 1U);
    }

    if (auto_mount_root) {
        char mnt_path[UTILITY_CFG_PATH_MAX];
        if (cfg_join_path(mnt_path, sizeof(mnt_path), "/mnt/arch-utils", norm_arch) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        cfg_copy_str(cfg->target_root, sizeof(cfg->target_root), mnt_path);
        cfg_copy_str(cfg->install_dir, sizeof(cfg->install_dir), mnt_path);
    }

    return UTILITY_SUCCESS;
}

static utility_error_t cfg_expand_and_store_path(char *dst, size_t dst_sz, const char *val) {
    char expanded[UTILITY_CFG_PATH_MAX];
    utility_error_t rc;

    if (cfg_check_safe_path_value(val) != 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    rc = utility_tri_cfg_expand_path(val, expanded, sizeof(expanded));
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (expanded[0] == '\0') {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    cfg_copy_str(dst, dst_sz, expanded);
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_cfg_set_kv(
    utility_tri_cfg_t *cfg,
    const char *key,
    const char *val,
    int *out_recognized
) {
    int ival;
    utility_error_t rc;

    if (out_recognized) {
        *out_recognized = 0;
    }
    if (!cfg || !key || !val) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    if (strcmp(key, "ARCH_UTILS_CONFIG_PATH") == 0) {
        if (out_recognized) *out_recognized = 1;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "debian_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        rc = cfg_expand_and_store_path(cfg->debian_dir, sizeof(cfg->debian_dir), val);
        if (rc == UTILITY_SUCCESS) {
            cfg->explicit_debian_dir = 1;
        }
        return rc;
    }
    if (strcmp(key, "fedora_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        rc = cfg_expand_and_store_path(cfg->fedora_dir, sizeof(cfg->fedora_dir), val);
        if (rc == UTILITY_SUCCESS) {
            cfg->explicit_fedora_dir = 1;
        }
        return rc;
    }
    if (strcmp(key, "arch_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        rc = cfg_expand_and_store_path(cfg->arch_dir, sizeof(cfg->arch_dir), val);
        if (rc == UTILITY_SUCCESS) {
            cfg->explicit_arch_dir = 1;
        }
        return rc;
    }
    if (strcmp(key, "target_root") == 0 || strcmp(key, "install_dir") == 0) {
        char expanded[UTILITY_CFG_PATH_MAX];
        if (out_recognized) *out_recognized = 1;
        rc = cfg_expand_and_store_path(expanded, sizeof(expanded), val);
        if (rc != UTILITY_SUCCESS) return rc;
        cfg_copy_str(cfg->target_root, sizeof(cfg->target_root), expanded);
        cfg_copy_str(cfg->install_dir, sizeof(cfg->install_dir), expanded);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "arch-utils_dir") == 0 || strcmp(key, "arch_utils_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->arch_utils_dir, sizeof(cfg->arch_utils_dir), val);
    }
    if (strcmp(key, "download_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->download_dir, sizeof(cfg->download_dir), val);
    }
    if (strcmp(key, "control_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->control_dir, sizeof(cfg->control_dir), val);
    }
    if (strcmp(key, "build_dir") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->build_dir, sizeof(cfg->build_dir), val);
    }
    if (strcmp(key, "arch-utils_db") == 0 || strcmp(key, "arch_utils_db") == 0) {
        if (out_recognized) *out_recognized = 1;
        rc = cfg_expand_and_store_path(cfg->arch_utils_db, sizeof(cfg->arch_utils_db), val);
        if (rc != UTILITY_SUCCESS) return rc;
        if (!cfg->explicit_debian_dir) {
            cfg_join_path(cfg->debian_dir, sizeof(cfg->debian_dir), cfg->arch_utils_db, "deb");
        }
        if (!cfg->explicit_fedora_dir) {
            cfg_join_path(cfg->fedora_dir, sizeof(cfg->fedora_dir), cfg->arch_utils_db, "rpm");
        }
        if (!cfg->explicit_arch_dir) {
            cfg_join_path(cfg->arch_dir, sizeof(cfg->arch_dir), cfg->arch_utils_db, "arch");
        }
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "target_sysroot") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->target_sysroot, sizeof(cfg->target_sysroot), val);
    }
    if (strcmp(key, "target_pkgs") == 0) {
        if (out_recognized) *out_recognized = 1;
        return cfg_expand_and_store_path(cfg->target_pkgs, sizeof(cfg->target_pkgs), val);
    }
    if (strcmp(key, "target_arch") == 0) {
        if (out_recognized) *out_recognized = 1;
        return utility_tri_cfg_set_target_spec(cfg, val, 0);
    }
    if (strcmp(key, "mirror_url") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_URL_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->mirror_url, sizeof(cfg->mirror_url), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "fedora_mirror_url") == 0 || strcmp(key, "rpm_mirror_url") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_URL_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->fedora_mirror_url, sizeof(cfg->fedora_mirror_url), val);
        cfg->has_rpm_repo_line = 1;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "arch_mirror_url") == 0 || strcmp(key, "alpm_mirror_url") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_URL_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->arch_mirror_url, sizeof(cfg->arch_mirror_url), val);
        cfg->has_arch_repo_line = 1;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "arch_repo_name") == 0 || strcmp(key, "arch_repo") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_STR_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->arch_repo_name, sizeof(cfg->arch_repo_name), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "suite") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_STR_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->suite, sizeof(cfg->suite), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "component") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= UTILITY_CFG_STR_MAX) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->component, sizeof(cfg->component), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "arch") == 0) {
        if (out_recognized) *out_recognized = 1;
        return utility_tri_cfg_set_target_spec(cfg, val, 0);
    }
    if (strcmp(key, "max_threads") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_int(val, UTILITY_CFG_MIN_THREADS, UTILITY_CFG_MAX_THREADS, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->max_threads = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "connect_timeout_ms") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_int(val, 100, 300000, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->connect_timeout_ms = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "io_timeout_ms") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_int(val, 100, 600000, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->io_timeout_ms = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "allow_live_root") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_bool(val, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->allow_live_root = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "clean_up") == 0 || strcmp(key, "cleanup") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_bool(val, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->clean_up = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "md5_checks") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_bool(val, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->md5_checks = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "gpg_check") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (cfg_parse_bool(val, &ival) != 0) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg->gpg_check = ival;
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "dpkg_host") == 0 || strcmp(key, "deb_host") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= sizeof(cfg->dpkg_host)) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->dpkg_host, sizeof(cfg->dpkg_host), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "rpm_host") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= sizeof(cfg->rpm_host)) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->rpm_host, sizeof(cfg->rpm_host), val);
        return UTILITY_SUCCESS;
    }
    if (strcmp(key, "pacman_host") == 0 || strcmp(key, "arch_host") == 0) {
        if (out_recognized) *out_recognized = 1;
        if (val[0] == '\0' || strlen(val) >= sizeof(cfg->pacman_host)) {
            return UTILITY_ERROR_INVALID_INPUT;
        }
        cfg_copy_str(cfg->pacman_host, sizeof(cfg->pacman_host), val);
        return UTILITY_SUCCESS;
    }

    return UTILITY_SUCCESS;
}

int utility_tri_cfg_host_sync_enabled(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro
) {
    const char *v;
    char low[32];
    size_t i;

    if (!cfg) {
        return 0;
    }
    if (distro == UTILITY_DISTRO_FEDORA) {
        v = cfg->rpm_host;
    } else if (distro == UTILITY_DISTRO_ARCH) {
        v = cfg->pacman_host;
    } else {
        v = cfg->dpkg_host;
    }
    if (!v || v[0] == '\0') {
        return 0;
    }
    for (i = 0; i < sizeof(low) - 1U && v[i] != '\0'; i++) {
        low[i] = (char)tolower((unsigned char)v[i]);
    }
    low[i] = '\0';

    if (strcmp(low, "no") == 0 || strcmp(low, "none") == 0 ||
        strcmp(low, "0") == 0 || strcmp(low, "false") == 0 ||
        strcmp(low, "off") == 0) {
        return 0;
    }
    if (strcmp(low, "yes") == 0 || strcmp(low, "auto") == 0 ||
        strcmp(low, "1") == 0 || strcmp(low, "true") == 0 ||
        strcmp(low, "on") == 0) {
        return 1;
    }
    return 0;
}

utility_error_t utility_tri_cfg_load_file(
    utility_tri_cfg_t *cfg,
    const char *path
) {
    FILE *fp;
    utility_error_t rc;

    if (!cfg || !path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    utility_tri_cfg_init(cfg);

    fp = fopen(path, "r");
    if (!fp) {
        return UTILITY_ERROR;
    }
    rc = cfg_parse_stream(cfg, fp, NULL, NULL);
    fclose(fp);
    if (rc == UTILITY_SUCCESS) {
        cfg->loaded_base = 1;
    }
    return rc;
}

utility_error_t utility_tri_cfg_load_default(utility_tri_cfg_t *cfg) {
    const char *env_path;
    FILE *fp;
    utility_error_t rc;

    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    utility_tri_cfg_init(cfg);

    env_path = getenv(UTILITY_CONFIG_ENV_VAR);
    if (env_path && env_path[0] != '\0') {
        fp = fopen(env_path, "r");
        if (!fp) {
            return UTILITY_ERROR;
        }
        rc = cfg_parse_stream(cfg, fp, NULL, NULL);
        fclose(fp);
        if (rc == UTILITY_SUCCESS) {
            cfg->loaded_base = 1;
        }
        return rc;
    }

    fp = fopen(UTILITY_DEFAULT_CONFIG_PATH, "r");
    if (!fp) {
        if (errno == ENOENT) {
            return UTILITY_SUCCESS;
        }
        return UTILITY_ERROR;
    }
    rc = cfg_parse_stream(cfg, fp, NULL, NULL);
    fclose(fp);
    if (rc == UTILITY_SUCCESS) {
        cfg->loaded_base = 1;
    }
    return rc;
}

utility_error_t utility_tri_cfg_overlay_file(
    utility_tri_cfg_t *cfg,
    const char *path,
    utility_cfg_extra_kv_fn extra_cb,
    void *extra_ctx
) {
    FILE *fp;
    utility_error_t rc;

    if (!cfg || !path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fp = fopen(path, "r");
    if (!fp) {
        return UTILITY_ERROR;
    }
    rc = cfg_parse_stream(cfg, fp, extra_cb, extra_ctx);
    fclose(fp);
    if (rc == UTILITY_SUCCESS) {
        cfg->loaded_overlay = 1;
    }
    return rc;
}

utility_error_t utility_tri_cfg_load_stack(
    utility_tri_cfg_t *cfg,
    const char *base_path,
    const char *overlay_path,
    utility_cfg_extra_kv_fn extra_cb,
    void *extra_ctx
) {
    utility_error_t rc;

    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (base_path) {
        rc = utility_tri_cfg_load_file(cfg, base_path);
    } else {
        rc = utility_tri_cfg_load_default(cfg);
    }
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (overlay_path) {
        rc = utility_tri_cfg_overlay_file(cfg, overlay_path, extra_cb, extra_ctx);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_cfg_resolve_paths(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    utility_repo_paths_t *out_paths
) {
    char computed_base[UTILITY_CFG_PATH_MAX];
    char norm_root[UTILITY_CFG_PATH_MAX];
    const char *distro_leaf = NULL;
    const char *explicit_base = NULL;
    int is_explicit = 0;

    if (!cfg || !out_paths) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(out_paths, 0, sizeof(*out_paths));

    switch (distro) {
        case UTILITY_DISTRO_DEBIAN:
            distro_leaf = "deb";
            explicit_base = cfg->debian_dir;
            is_explicit = cfg->explicit_debian_dir;
            break;
        case UTILITY_DISTRO_FEDORA:
            distro_leaf = "rpm";
            explicit_base = cfg->fedora_dir;
            is_explicit = cfg->explicit_fedora_dir;
            break;
        case UTILITY_DISTRO_ARCH:
            distro_leaf = "arch";
            explicit_base = cfg->arch_dir;
            is_explicit = cfg->explicit_arch_dir;
            break;
        default:
            return UTILITY_ERROR_INVALID_INPUT;
    }

    {
        const char *db_root = (cfg->arch_utils_db[0] != '\0')
                                  ? cfg->arch_utils_db
                                  : UTILITY_DEFAULT_ARCH_UTILS_DB;
        char derived_default[UTILITY_CFG_PATH_MAX];
        int direct_override = 0;

        derived_default[0] = '\0';
        (void)cfg_join_path(derived_default, sizeof(derived_default), db_root, distro_leaf);
        if (explicit_base && explicit_base[0] != '\0' &&
            strcmp(explicit_base, derived_default) != 0) {
            direct_override = 1;
        }

        if (is_explicit || direct_override) {
            if (!explicit_base || explicit_base[0] == '\0') {
                return UTILITY_ERROR_INVALID_INPUT;
            }
            cfg_copy_str(computed_base, sizeof(computed_base), explicit_base);
        } else {
            int is_live_root = 0;

            if (cfg->target_root[0] != '\0' &&
                cfg_normalize_path_lexical(cfg->target_root, norm_root, sizeof(norm_root)) == 0 &&
                strcmp(norm_root, "/") == 0) {
                is_live_root = 1;
            }

            if (is_live_root || cfg->target_root[0] == '\0') {
                /* Live root '/': use host arch-utils_db/{deb,rpm,arch} */
                if (cfg_join_path(computed_base, sizeof(computed_base), db_root, distro_leaf) != 0) {
                    return UTILITY_ERROR_BUFFER_OVERFLOW;
                }
            } else {
                /* Non-'/' target sysroot: re-anchor DB inside <sysroot>/<db_root>/{deb,rpm,arch} */
                char sysroot_db[UTILITY_CFG_PATH_MAX];
                size_t rlen;

                if (cfg_normalize_path_lexical(cfg->target_root, norm_root, sizeof(norm_root)) != 0) {
                    return UTILITY_ERROR_INVALID_INPUT;
                }
                rlen = strlen(norm_root);
                if (strncmp(db_root, norm_root, rlen) == 0 &&
                    (db_root[rlen] == '/' || db_root[rlen] == '\0')) {
                    cfg_copy_str(sysroot_db, sizeof(sysroot_db), db_root);
                } else {
                    if (cfg_join_path(sysroot_db, sizeof(sysroot_db), norm_root, db_root) != 0) {
                        return UTILITY_ERROR_BUFFER_OVERFLOW;
                    }
                }
                if (cfg_join_path(computed_base, sizeof(computed_base), sysroot_db, distro_leaf) != 0) {
                    return UTILITY_ERROR_BUFFER_OVERFLOW;
                }
            }
        }
    }

    cfg_copy_str(out_paths->base_dir, sizeof(out_paths->base_dir), computed_base);
    if (cfg_join_path(out_paths->pkginfo_bin, sizeof(out_paths->pkginfo_bin), computed_base, "pkginfo.bin") != 0 ||
        cfg_join_path(out_paths->autocomplete_bin, sizeof(out_paths->autocomplete_bin), computed_base, "autocomplete.bin") != 0 ||
        cfg_join_path(out_paths->installed_dir, sizeof(out_paths->installed_dir), computed_base, "installed") != 0 ||
        cfg_join_path(out_paths->cache_dir, sizeof(out_paths->cache_dir), computed_base, "cache") != 0 ||
        cfg_join_path(out_paths->installed_pkg_bin, sizeof(out_paths->installed_pkg_bin), computed_base, "installed_pkg.bin") != 0 ||
        cfg_join_path(out_paths->installed_autocomplete_bin, sizeof(out_paths->installed_autocomplete_bin), computed_base, "installed_autocomplete.bin") != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_cfg_check_live_root(
    const utility_tri_cfg_t *cfg,
    int *out_is_live_root
) {
    char lexical[UTILITY_CFG_PATH_MAX];
    struct stat st_root;
    struct stat st_target;
    const char *env_val;
    int is_root = 0;

    if (out_is_live_root) {
        *out_is_live_root = 0;
    }
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (cfg->target_root[0] == '\0') {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    if (cfg_normalize_path_lexical(cfg->target_root, lexical, sizeof(lexical)) != 0) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    if (strcmp(lexical, "/") == 0) {
        is_root = 1;
    } else if (stat("/", &st_root) == 0 && stat(cfg->target_root, &st_target) == 0) {
        if (st_target.st_dev == st_root.st_dev && st_target.st_ino == st_root.st_ino) {
            is_root = 1;
        }
    }

    if (out_is_live_root) {
        *out_is_live_root = is_root;
    }

    if (is_root) {
        env_val = getenv(UTILITY_LIVE_ROOT_ENV_VAR);
        if (!cfg->allow_live_root || !env_val || strcmp(env_val, "1") != 0) {
            return UTILITY_ERR_LIVE_ROOT_BLOCKED;
        }
    }

    return UTILITY_SUCCESS;
}
