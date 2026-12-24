/******************************************************************************
- Filename:    utility_antimatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Pure C89 Decontamination Chamber Gateway & Anti-Matter Gatekeeper
               (zero extern globals, zero _XOPEN_SOURCE/realpath hacks).
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_portable.h"
#include "utility_antimatter.h"
#include "utility_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <limits.h>

/* Cold-start environment probe metadata (defined locally inside Layer 0) */
utility_decon_ctx_t g_env_info;

/* ELF Machine Architecture constants (e_machine) */
#define RUNE_EM_386      3U
#define RUNE_EM_ARM      40U
#define RUNE_EM_X86_64   62U
#define RUNE_EM_AARCH64  183U
#define RUNE_EM_RISCV    243U

static void am_free_and_null(char **ptr) {
    if (ptr && *ptr) {
        free(*ptr);
        *ptr = NULL;
    }
}

static char *am_dup_str(const char *s) {
    size_t n;
    char *copy;
    if (!s) {
        return NULL;
    }
    n = strlen(s);
    copy = (char *)malloc(n + 1U);
    if (!copy) {
        return NULL;
    }
    memcpy(copy, s, n + 1U);
    return copy;
}

/* Lexical path normalizer: collapses // and /./, rejects .. traversal */
static int am_normalize_lexical(const char *in, char *out, size_t out_sz) {
    size_t r = 0;
    size_t w = 0;

    if (!in || !out || out_sz < 2U) {
        return -1;
    }

    if (in[0] == '/') {
        out[w++] = '/';
        while (in[r] == '/') {
            r++;
        }
    }

    while (in[r] != '\0') {
        size_t seg_start = r;
        size_t seg_len;
        while (in[r] != '\0' && in[r] != '/') {
            r++;
        }
        seg_len = r - seg_start;
        while (in[r] == '/') {
            r++;
        }
        if (seg_len == 0U || (seg_len == 1U && in[seg_start] == '.')) {
            continue;
        }
        if (seg_len == 2U && in[seg_start] == '.' && in[seg_start + 1U] == '.') {
            return -1;
        }
        if (w > 0U && out[w - 1U] != '/') {
            if (w + 1U >= out_sz) {
                return -1;
            }
            out[w++] = '/';
        }
        if (w + seg_len >= out_sz) {
            return -1;
        }
        memcpy(out + w, in + seg_start, seg_len);
        w += seg_len;
    }

    if (w == 0U) {
        out[w++] = '/';
    }
    out[w] = '\0';
    return 0;
}

/* Returns 1 if path starts with prefix on a path-segment boundary */
static int path_has_prefix(const char *path, const char *prefix, size_t prefix_len) {
    if (!path || !prefix || prefix_len == 0U) {
        return 0;
    }
    if (strcmp(prefix, "/") == 0) {
        return (path[0] == '/');
    }
    if (strncmp(path, prefix, prefix_len) != 0) {
        return 0;
    }
    return (path[prefix_len] == '\0' || path[prefix_len] == '/');
}

static int am_arch_matches_machine(const char *arch, unsigned short e_machine) {
    if (!arch || arch[0] == '\0') {
        return 1;
    }
    if (strcmp(arch, "amd64") == 0 || strcmp(arch, "x86_64") == 0) {
        return (e_machine == RUNE_EM_X86_64 || e_machine == RUNE_EM_386) ? 1 : 0;
    }
    if (strcmp(arch, "i386") == 0 || strcmp(arch, "i686") == 0) {
        return (e_machine == RUNE_EM_386) ? 1 : 0;
    }
    if (strcmp(arch, "arm64") == 0 || strcmp(arch, "aarch64") == 0) {
        return (e_machine == RUNE_EM_AARCH64) ? 1 : 0;
    }
    if (strcmp(arch, "armhf") == 0 || strcmp(arch, "armel") == 0 || strcmp(arch, "arm") == 0) {
        return (e_machine == RUNE_EM_ARM) ? 1 : 0;
    }
    if (strcmp(arch, "riscv64") == 0 || strcmp(arch, "riscv") == 0) {
        return (e_machine == RUNE_EM_RISCV) ? 1 : 0;
    }
    return 1;
}

void utility_antimatter_purge_env(void) {
    /* Scrub cross-compilation & multi-arch environment variables */
    unsetenv("DEB_BUILD_ARCH");
    unsetenv("DEB_BUILD_GNU_TYPE");
    unsetenv("DEB_HOST_ARCH");
    unsetenv("DEB_HOST_GNU_TYPE");
    unsetenv("PKG_CONFIG_PATH");
    unsetenv("PKG_CONFIG_SYSROOT_DIR");
    unsetenv("PKG_CONFIG_LIBDIR");
    unsetenv("SYSROOT");
    unsetenv("CC");
    unsetenv("CXX");
    unsetenv("AR");
    unsetenv("RANLIB");
    unsetenv("STRIP");
    unsetenv("CFLAGS");
    unsetenv("CXXFLAGS");
    unsetenv("LDFLAGS");
}

void utility_antimatter_purge_cfg(utility_tri_cfg_t *cfg) {
    if (cfg) {
        cfg->target_root[0] = '\0';
        cfg->arch[0] = '\0';
        cfg->allow_live_root = 0;
    }
    utility_antimatter_purge_env();
}

void utility_antimatter_plunger_cfg(utility_tri_cfg_t *cfg, int verbose) {
    int dirty = 0;
    const char *deb_host = getenv("DEB_HOST_ARCH");
    const char *pkg_path = getenv("PKG_CONFIG_PATH");

    if ((cfg && (cfg->arch[0] != '\0' || cfg->target_root[0] != '\0')) ||
        (deb_host && deb_host[0] != '\0') ||
        (pkg_path && pkg_path[0] != '\0')) {
        dirty = 1;
    }

    if (dirty && verbose) {
        printf("\033[1;33m[fecal-detected]\033[0m Lingering target state residue detected ");
        if (cfg && cfg->arch[0] != '\0') {
            printf("(arch='%s') ", cfg->arch);
        }
        if (cfg && cfg->target_root[0] != '\0') {
            printf("(target_root='%s') ", cfg->target_root);
        }
        if (deb_host && deb_host[0] != '\0') {
            printf("(DEB_HOST_ARCH='%s') ", deb_host);
        }
        printf("Plunging clean to baseline.\n");
    }

    utility_antimatter_purge_cfg(cfg);
}

void utility_antimatter_purge_state(utility_antimatter_state_t *state) {
    if (state) {
        am_free_and_null(state->target_sysroot);
        if (state->target_install_dir) {
            *(state->target_install_dir) = NULL;
        }
        am_free_and_null(state->target_arch);
        am_free_and_null(state->dpkg_host);
        if (state->system_install_root) {
            am_free_and_null(state->system_install_root);
            if (state->install_dir_internal && state->install_dir_internal[0] != '\0') {
                *(state->system_install_root) = am_dup_str(state->install_dir_internal);
            } else {
                *(state->system_install_root) = am_dup_str("/");
            }
        }
    }
    utility_antimatter_purge_env();
}

void utility_antimatter_plunger_state(utility_antimatter_state_t *state, int verbose) {
    int dirty = 0;
    const char *deb_host = getenv("DEB_HOST_ARCH");
    const char *pkg_path = getenv("PKG_CONFIG_PATH");
    const char *t_arch = (state && state->target_arch) ? *(state->target_arch) : NULL;
    const char *t_root = (state && state->target_sysroot) ? *(state->target_sysroot) : NULL;

    if ((t_arch && t_arch[0] != '\0') ||
        (t_root && t_root[0] != '\0') ||
        (deb_host && deb_host[0] != '\0') ||
        (pkg_path && pkg_path[0] != '\0')) {
        dirty = 1;
    }

    if (dirty && verbose) {
        printf("\033[1;33m[fecal-detected]\033[0m Lingering target state residue detected ");
        if (t_arch) {
            printf("(target_arch='%s') ", t_arch);
        }
        if (t_root) {
            printf("(target_sysroot='%s') ", t_root);
        }
        if (deb_host) {
            printf("(DEB_HOST_ARCH='%s') ", deb_host);
        }
        printf("Plunging clean to NULL baseline.\n");
    }

    utility_antimatter_purge_state(state);
}

void utility_antimatter_purge(void) {
    utility_antimatter_purge_env();
}

void utility_antimatter_plunger(int verbose) {
    utility_antimatter_plunger_state(NULL, verbose);
}

utility_decon_status_t utility_antimatter_validate_deb_meta(
    utility_exec_mode_t  mode,
    const char          *expected_deb_arch,
    const char          *pkg_deb_arch
) {
    const char *host_native_arch = NULL;

    if (!pkg_deb_arch || pkg_deb_arch[0] == '\0') {
        return UTILITY_DECON_OK;
    }

    if (strcmp(pkg_deb_arch, "all") == 0) {
        return UTILITY_DECON_OK;
    }

    if (mode == UTILITY_MODE_HOST) {
        host_native_arch = utility_host_get_arch();
        if (!host_native_arch || strcmp(host_native_arch, "unknown") == 0) {
            host_native_arch = "amd64";
        }
        if (strcmp(host_native_arch, "x86_64") == 0) {
            host_native_arch = "amd64";
        } else if (strcmp(host_native_arch, "aarch64") == 0) {
            host_native_arch = "arm64";
        }
        if (strcmp(pkg_deb_arch, host_native_arch) != 0) {
            return UTILITY_DECON_ERR_ARCH_MISMATCH;
        }
    } else if (mode == UTILITY_MODE_TARGET) {
        if (expected_deb_arch && expected_deb_arch[0] != '\0') {
            if (strcmp(pkg_deb_arch, expected_deb_arch) != 0 &&
                strcmp(pkg_deb_arch, "all") != 0) {
                return UTILITY_DECON_ERR_ARCH_MISMATCH;
            }
        }
    }

    return UTILITY_DECON_OK;
}

utility_decon_status_t utility_antimatter_validate_payload_arch(
    utility_exec_mode_t  mode,
    const char          *expected_arch,
    const unsigned char *buf,
    unsigned long        len
) {
    unsigned char ei_class = 0;
    unsigned char ei_data = 0;
    unsigned short e_machine = 0;
    const char *check_arch = NULL;

    if (!buf || len < 20UL) {
        return UTILITY_DECON_OK;
    }

    if (buf[0] != 0x7FU || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F') {
        return UTILITY_DECON_OK;
    }

    ei_class = buf[4];
    ei_data  = buf[5];

    if (ei_class != 1U && ei_class != 2U) {
        return UTILITY_DECON_OK;
    }

    if (ei_data == 2U) {
        e_machine = (unsigned short)(((unsigned int)buf[18] << 8) | (unsigned int)buf[19]);
    } else {
        e_machine = (unsigned short)((unsigned int)buf[18] | ((unsigned int)buf[19] << 8));
    }

    if (mode == UTILITY_MODE_HOST) {
        check_arch = utility_host_get_arch();
        if (!check_arch || strcmp(check_arch, "unknown") == 0) {
            check_arch = "amd64";
        }
        if (!am_arch_matches_machine(check_arch, e_machine)) {
            return UTILITY_DECON_ERR_ARCH_MISMATCH;
        }
    } else if (mode == UTILITY_MODE_TARGET) {
        if (expected_arch && expected_arch[0] != '\0') {
            if (!am_arch_matches_machine(expected_arch, e_machine)) {
                return UTILITY_DECON_ERR_ARCH_MISMATCH;
            }
        }
    }

    return UTILITY_DECON_OK;
}

utility_decon_status_t utility_antimatter_validate_payload(
    utility_exec_mode_t  mode,
    const unsigned char *buf,
    unsigned long        len
) {
    return utility_antimatter_validate_payload_arch(mode, NULL, buf, len);
}

utility_decon_status_t utility_antimatter_assert_boundary(
    const char *allowed_root,
    const char *candidate_path,
    const char *symlink_target
) {
    char norm_root[PATH_MAX];
    char norm_cand[PATH_MAX];
    size_t root_len = 0;

    if (!allowed_root || allowed_root[0] == '\0') {
        allowed_root = "/";
    }

    if (!candidate_path || candidate_path[0] == '\0') {
        return UTILITY_DECON_OK;
    }

    if (am_normalize_lexical(allowed_root, norm_root, sizeof(norm_root)) != 0) {
        return UTILITY_DECON_ERR_BOUNDARY;
    }
    root_len = strlen(norm_root);

    if (root_len > 1U && norm_root[root_len - 1U] == '/') {
        norm_root[root_len - 1U] = '\0';
        root_len--;
    }

    if (strstr(candidate_path, "../") != NULL ||
        strstr(candidate_path, "/..") != NULL ||
        strcmp(candidate_path, "..") == 0) {
        return UTILITY_DECON_ERR_BOUNDARY;
    }

    if (candidate_path[0] == '/') {
        if (am_normalize_lexical(candidate_path, norm_cand, sizeof(norm_cand)) != 0) {
            return UTILITY_DECON_ERR_BOUNDARY;
        }
        if (strcmp(norm_root, "/") != 0) {
            if (!path_has_prefix(norm_cand, norm_root, root_len)) {
                return UTILITY_DECON_ERR_BOUNDARY;
            }
        }
    }

    if (symlink_target && symlink_target[0] != '\0') {
        if (strstr(symlink_target, "../") != NULL ||
            strstr(symlink_target, "/..") != NULL ||
            strcmp(symlink_target, "..") == 0) {
            return UTILITY_DECON_ERR_BOUNDARY;
        }
        if (symlink_target[0] == '/' && strcmp(norm_root, "/") != 0) {
            char norm_link[PATH_MAX];
            if (am_normalize_lexical(symlink_target, norm_link, sizeof(norm_link)) != 0) {
                return UTILITY_DECON_ERR_BOUNDARY;
            }
            if (!path_has_prefix(norm_link, norm_root, root_len)) {
                return UTILITY_DECON_ERR_BOUNDARY;
            }
        }
    }

    return UTILITY_DECON_OK;
}

static int am_join_subpath(char *dst, size_t dst_sz, const char *root, const char *rel) {
    size_t rlen = strlen(root);
    size_t rellen = strlen(rel);
    int need_slash = (rlen > 0U && root[rlen - 1U] != '/') ? 1 : 0;
    if (rlen + (size_t)need_slash + rellen + 1U > dst_sz) {
        return -1;
    }
    memcpy(dst, root, rlen);
    if (need_slash) {
        dst[rlen] = '/';
        rlen++;
    }
    memcpy(dst + rlen, rel, rellen + 1U);
    return 0;
}

utility_decon_status_t utility_antimatter_probe_environment(
    const char          *sysroot,
    utility_decon_ctx_t *out_info
) {
    struct stat st;
    const char *target_root;
    char check_path[PATH_MAX];
    const char *harch;
    size_t n;

    if (!out_info) {
        return UTILITY_DECON_ERR_BOUNDARY;
    }

    memset(out_info, 0, sizeof(*out_info));
    target_root = (sysroot && sysroot[0] != '\0') ? sysroot : "/";

    harch = utility_host_get_arch();
    if (harch) {
        n = strlen(harch);
        if (n >= sizeof(out_info->host_arch)) {
            n = sizeof(out_info->host_arch) - 1U;
        }
        memcpy(out_info->host_arch, harch, n);
        out_info->host_arch[n] = '\0';
    }

    n = strlen(target_root);
    if (n >= sizeof(out_info->sysroot)) {
        n = sizeof(out_info->sysroot) - 1U;
    }
    memcpy(out_info->sysroot, target_root, n);
    out_info->sysroot[n] = '\0';

    if (am_join_subpath(check_path, sizeof(check_path), target_root, "lib64") == 0) {
        if (lstat(check_path, &st) == 0 && S_ISLNK(st.st_mode)) {
            out_info->is_usr_merged = 1;
        }
    }

    if (am_join_subpath(check_path, sizeof(check_path), target_root, "var/lib/dpkg/status") == 0) {
        if (stat(check_path, &st) == 0) {
            out_info->dpkg_status_present = 1;
        }
    }

    return UTILITY_DECON_OK;
}

int utility_antimatter_is_core_package(const char *pkg_name) {
    if (!pkg_name || pkg_name[0] == '\0') {
        return 0;
    }

    if (strcmp(pkg_name, "libc6") == 0 ||
        strcmp(pkg_name, "libc-bin") == 0 ||
        strcmp(pkg_name, "libgcc-s1") == 0 ||
        strcmp(pkg_name, "gcc-16-base") == 0 ||
        strcmp(pkg_name, "libstdc++6") == 0 ||
        strncmp(pkg_name, "ld-linux", 8) == 0) {
        return 1;
    }

    return 0;
}

utility_decon_status_t utility_antimatter_shield_check(
    const char *sysroot,
    const char *pkg_name,
    int         override_flag
) {
    (void)sysroot;
    (void)pkg_name;
    (void)override_flag;
    return UTILITY_DECON_OK;
}
