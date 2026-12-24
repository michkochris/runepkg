/******************************************************************************
- Filename:    utility_config.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Global configuration parser, environment variable resolver, and runtime path setup engine
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_portable.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <ctype.h>
#include <libgen.h>
#include <time.h>

#include "utility_utilities.h"
#include "utility_config.h"
#include "runepkg_config.h"
#include "utility_psychic.h"
#include "utility_antimatter.h"

/* Define PATH_MAX if not defined */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* --- Global Path & Flag Variables Definitions --- */
char *g_utility_base_dir = NULL;
char *g_control_dir = NULL;
char *g_utility_db_dir = NULL;
char *g_install_dir_internal = NULL;
char *g_system_install_root = NULL;
char *g_pkglist_txt_path = NULL;
char *g_pkglist_bin_path = NULL;
char *g_utility_lists_dir = NULL;
char *g_download_dir = NULL;
char *g_build_dir = NULL;

int g_verbose_mode = 0;
int g_force_mode = 0;
int g_completion_mode = 0;
int g_did_install = 0;
int g_debug_mode = 0;
int g_auto_confirm_deps = 0;
int g_auto_confirm_siblings = 0;
int g_asked_siblings = 0;
char *g_debs_dir = NULL;
char *g_target_sysroot = NULL;
char *g_target_install_dir = NULL; /* Legacy alias pointing to g_target_sysroot */
char *g_target_arch = NULL;
char *g_log_dir = NULL;
char *g_dpkg_host = NULL;
int g_md5_checks = 1;
int g_verify_signatures = 0;

RuneSource **g_sources = NULL;
int g_sources_count = 0;

int g_cleanup_extract_dirs = 1;
int g_batch_mode = 0;
int g_bootstrap_mode = 0;
struct utility_hash_table *g_batch_planned_packages = NULL;

ActiveState g_active_state = {NULL, NULL, NULL, NULL, 0};
TargetProfile *g_active_profile = NULL;
static char *s_cli_pinned_profile = NULL;

/* --- Internal Function Declarations --- */
void omni_config_cleanup(void);
void omni_config_load_sources(const char *filepath);
char *omni_config_get_registry_path(const char *preferred_config);
char *omni_config_find_in_registry(void);
void omni_config_register_directory(const char *config_path);

static void sync_db_derived_paths(void) {
    if (!g_utility_db_dir || g_utility_db_dir[0] == '\0') return;
    utility_util_free_and_null(&g_pkglist_txt_path);
    utility_util_free_and_null(&g_pkglist_bin_path);
    utility_util_free_and_null(&g_utility_lists_dir);
    g_pkglist_txt_path = utility_util_concat_path(g_utility_db_dir, "runepkg_autocomplete.txt");
    g_pkglist_bin_path = utility_util_concat_path(g_utility_db_dir, "runepkg_autocomplete.bin");
    g_utility_lists_dir = utility_util_concat_path(g_utility_db_dir, "lists");
    if (g_utility_db_dir && g_utility_db_dir[0] != '\0') {
        utility_util_create_dir_recursive(g_utility_db_dir, 0755);
    }
    if (g_utility_lists_dir && g_utility_lists_dir[0] != '\0') {
        utility_util_create_dir_recursive(g_utility_lists_dir, 0755);
    }
}

/* --- Path & Database Helper Functions --- */

static void normalize_and_get_db_dir(const char *root, char *buf, size_t buflen) {
    char temp[PATH_MAX];
    size_t len;

    if (!root || root[0] == '\0' || strcmp(root, "/") == 0) {
        snprintf(buf, buflen, "/srv/lib/runepkg_dir/runepkg_db");
        return;
    }
    snprintf(temp, sizeof(temp), "%s", root);
    len = strlen(temp);
    while (len > 1 && temp[len - 1] == '/') {
        temp[len - 1] = '\0';
        len--;
    }
    if (strstr(temp, "srv/lib/runepkg_dir/runepkg_db") != NULL) {
        snprintf(buf, buflen, "%s", temp);
    } else {
        snprintf(buf, buflen, "%s/srv/lib/runepkg_dir/runepkg_db", temp);
    }
}

const char *omni_config_get_effective_db_dir(void) {
    static char s_db_buf[PATH_MAX];
    const char *target_root = NULL;

    if (g_target_sysroot && g_target_sysroot[0] != '\0') {
        target_root = g_target_sysroot;
    } else if (g_active_profile && g_active_profile->sysroot && g_active_profile->sysroot[0] != '\0') {
        target_root = g_active_profile->sysroot;
    } else if (g_install_dir_internal && strcmp(g_install_dir_internal, "/") != 0) {
        target_root = g_install_dir_internal;
    }

    if (target_root && strcmp(target_root, "/") != 0) {
        normalize_and_get_db_dir(target_root, s_db_buf, sizeof(s_db_buf));
        utility_util_create_dir_recursive(s_db_buf, 0755);
        if (!g_utility_db_dir || strcmp(g_utility_db_dir, s_db_buf) != 0) {
            if (g_utility_db_dir) {
                free(g_utility_db_dir);
            }
            g_utility_db_dir = strdup(s_db_buf);
        }
        sync_db_derived_paths();
        return g_utility_db_dir;
    }

    if (g_utility_db_dir && g_utility_db_dir[0] != '\0') {
        utility_util_create_dir_recursive(g_utility_db_dir, 0755);
        sync_db_derived_paths();
        return g_utility_db_dir;
    }

    normalize_and_get_db_dir(NULL, s_db_buf, sizeof(s_db_buf));
    utility_util_create_dir_recursive(s_db_buf, 0755);
    if (!g_utility_db_dir || strcmp(g_utility_db_dir, s_db_buf) != 0) {
        if (g_utility_db_dir) free(g_utility_db_dir);
        g_utility_db_dir = strdup(s_db_buf);
    }
    sync_db_derived_paths();
    return g_utility_db_dir;
}

int omni_config_get_profile_paths(const char *profile_name, char *out_sysroot, size_t sysroot_sz, char *out_db_dir, size_t db_sz) {
    if (!profile_name || profile_name[0] == '\0') return -1;

    if (out_sysroot && sysroot_sz > 0) {
        snprintf(out_sysroot, sysroot_sz, "/mnt/runepkg/%s", profile_name);
    }
    if (out_db_dir && db_sz > 0) {
        snprintf(out_db_dir, db_sz, "/mnt/runepkg/%s/srv/lib/runepkg_dir/runepkg_db", profile_name);
    }
    return 0;
}

int omni_config_provision_target_sysroot_config(const char *sysroot_path, const TargetProfile *profile) {
    char etc_dir[PATH_MAX];
    char config_file[PATH_MAX];
    char registry_file[PATH_MAX];
    char active_file[PATH_MAX];
    FILE *f;

    if (!sysroot_path || sysroot_path[0] == '\0') return -1;

    snprintf(etc_dir, sizeof(etc_dir), "%.*s/etc/runepkg", (int)(sizeof(etc_dir) - 64), sysroot_path);
    utility_util_create_dir_recursive(etc_dir, 0755);

    /* Provision <sysroot>/etc/runepkg/runepkgconfig */
    snprintf(config_file, sizeof(config_file), "%.*s/runepkgconfig", (int)(sizeof(config_file) - 32), etc_dir);
    if (!utility_util_file_exists(config_file)) {
        f = fopen(config_file, "w");
        if (f) {
            fprintf(f, "# Target Sysroot Self-Contained runepkg Configuration\n");
            fprintf(f, "runepkg_dir=/srv/lib/runepkg_dir\n");
            fprintf(f, "control_dir=/srv/lib/runepkg_dir/control_dir\n");
            fprintf(f, "install_dir=/\n");
            fprintf(f, "runepkg_db=/srv/lib/runepkg_dir/runepkg_db\n");
            fprintf(f, "download_dir=/srv/lib/runepkg_dir/download_dir\n");
            fprintf(f, "build_dir=/srv/lib/runepkg_dir/build_dir\n");
            fprintf(f, "target_deb=/srv/lib/runepkg_dir/target_deb\n");
            fprintf(f, "cleanup=yes\n");
            fprintf(f, "md5_checks=yes\n");
            fclose(f);
        }
    }

    /* Provision <sysroot>/etc/runepkg/config_registry.txt */
    snprintf(registry_file, sizeof(registry_file), "%.*s/config_registry.txt", (int)(sizeof(registry_file) - 32), etc_dir);
    if (!utility_util_file_exists(registry_file)) {
        f = fopen(registry_file, "w");
        if (f) {
            fprintf(f, "%s = %s\n", sysroot_path, "/etc/runepkg/runepkgconfig");
            fclose(f);
        }
    }

    /* Provision <sysroot>/etc/runepkg/active_target.conf */
    snprintf(active_file, sizeof(active_file), "%.*s/active_target.conf", (int)(sizeof(active_file) - 32), etc_dir);
    f = fopen(active_file, "w");
    if (f) {
        fprintf(f, "ACTIVE_TARGET=%s\n", (profile && profile->name) ? profile->name : "native");
        fprintf(f, "ACTIVE_TRIPLET=%s\n", (profile && profile->triplet) ? profile->triplet : "");
        fprintf(f, "ACTIVE_SYSROOT=/\n");
        fprintf(f, "ACTIVATED_AT=%ld\n", (long)time(NULL));
        fclose(f);
    }

    return 0;
}

int omni_config_activate_profile(const char *profile_name) {
    TargetProfile *profile;
    char sysroot_buf[PATH_MAX];
    char db_buf[PATH_MAX];

    if (!profile_name || profile_name[0] == '\0') return -1;

    profile = omni_config_load_profile(profile_name);
    if (!profile) return -1;

    if (s_cli_pinned_profile != profile_name) {
        utility_util_free_and_null(&s_cli_pinned_profile);
        s_cli_pinned_profile = strdup(profile->name ? profile->name : profile_name);
    }

    if (g_active_profile) {
        omni_config_free_profile(g_active_profile);
    }
    g_active_profile = profile;

    if (profile->deb_host_arch && profile->deb_host_arch[0] != '\0') {
        utility_util_free_and_null(&g_target_arch);
        g_target_arch = strdup(profile->deb_host_arch);
    }

    omni_config_get_profile_paths(profile->name, sysroot_buf, sizeof(sysroot_buf), db_buf, sizeof(db_buf));

    utility_util_free_and_null(&g_target_sysroot);
    g_target_sysroot = strdup(sysroot_buf);
    g_target_install_dir = g_target_sysroot; /* Sync legacy alias */

    if (g_target_sysroot && g_target_sysroot[0] != '\0' && strcmp(g_target_sysroot, "/") != 0) {
        char control_buf[PATH_MAX];
        char download_buf[PATH_MAX];
        snprintf(control_buf, sizeof(control_buf), "%s/srv/lib/runepkg_dir/control_dir", g_target_sysroot);
        snprintf(download_buf, sizeof(download_buf), "%s/srv/lib/runepkg_dir/download_dir", g_target_sysroot);
        utility_util_free_and_null(&g_control_dir);
        g_control_dir = strdup(control_buf);
        utility_util_free_and_null(&g_download_dir);
        g_download_dir = strdup(download_buf);
    }

    utility_util_free_and_null(&g_utility_db_dir);
    g_utility_db_dir = strdup(db_buf);
    sync_db_derived_paths();

    utility_util_create_dir_recursive(g_target_sysroot, 0755);
    utility_util_create_dir_recursive(g_control_dir, 0755);
    utility_util_create_dir_recursive(g_download_dir, 0755);
    utility_util_create_dir_recursive(g_utility_db_dir, 0755);
    if (g_utility_lists_dir) {
        utility_util_create_dir_recursive(g_utility_lists_dir, 0755);
    }

    omni_config_provision_target_sysroot_config(g_target_sysroot, g_active_profile);
    return 0;
}

const char *omni_config_resolve_target(const char *cli_target) {
    if (cli_target && cli_target[0] != '\0') {
        return cli_target;
    }
    if (g_active_state.active_target && g_active_state.active_target[0] != '\0') {
        return g_active_state.active_target;
    }
    if (g_target_arch && g_target_arch[0] != '\0') {
        return g_target_arch;
    }
    return NULL;
}

/* --- External Global Variables --- */
extern int g_verbose_mode;

/* --- Profile Management --- */

TargetProfile *omni_config_load_profile(const char *profile_name) {
    char *profiles_dir;
    char profile_path[PATH_MAX];
    TargetProfile *profile;
    utility_target_spec_t spec;

    if (!profile_name || profile_name[0] == '\0') return NULL;

    profile_path[0] = '\0';
    profiles_dir = omni_config_resolve_path(NULL, 2);
    if (profiles_dir) {
        snprintf(profile_path, sizeof(profile_path), "%s/%s.conf", profiles_dir, profile_name);
        free(profiles_dir);
    }

    if (profile_path[0] == '\0' || !utility_util_file_exists(profile_path)) {
        if (access("/etc/runepkg/targets/", R_OK) == 0) {
            snprintf(profile_path, sizeof(profile_path), "/etc/runepkg/targets/%s.conf", profile_name);
        }
        if (!utility_util_file_exists(profile_path)) {
            if (access("targets/", R_OK) == 0) {
                snprintf(profile_path, sizeof(profile_path), "targets/%s.conf", profile_name);
            }
        }
    }

    profile = (TargetProfile *)calloc(1, sizeof(TargetProfile));
    if (!profile) return NULL;

    if (utility_util_file_exists(profile_path)) {
        profile->name = strdup(profile_name);
        profile->arch = utility_util_get_config_value(profile_path, "arch", '=');
        profile->subarch = utility_util_get_config_value(profile_path, "subarch", '=');
        profile->abi = utility_util_get_config_value(profile_path, "abi", '=');
        profile->float_type = utility_util_get_config_value(profile_path, "float", '=');
        profile->libc = utility_util_get_config_value(profile_path, "libc", '=');
        profile->triplet = utility_util_get_config_value(profile_path, "triplet", '=');
        profile->deb_host_arch = utility_util_get_config_value(profile_path, "deb_host_arch", '=');
        profile->sysroot = utility_util_get_config_value(profile_path, "sysroot", '=');
        profile->crosstools = utility_util_get_config_value(profile_path, "crosstools", '=');
        profile->cross_bin = utility_util_get_config_value(profile_path, "cross_bin", '=');

        profile->cc = utility_util_get_config_value(profile_path, "CC", '=');
        profile->cxx = utility_util_get_config_value(profile_path, "CXX", '=');
        profile->ld = utility_util_get_config_value(profile_path, "LD", '=');
        profile->ar = utility_util_get_config_value(profile_path, "AR", '=');
        profile->ranlib = utility_util_get_config_value(profile_path, "RANLIB", '=');
        profile->strip = utility_util_get_config_value(profile_path, "STRIP", '=');
        profile->readelf = utility_util_get_config_value(profile_path, "READELF", '=');
        profile->cflags = utility_util_get_config_value(profile_path, "CFLAGS", '=');
        profile->cxxflags = utility_util_get_config_value(profile_path, "CXXFLAGS", '=');
        profile->ldflags = utility_util_get_config_value(profile_path, "LDFLAGS", '=');
        profile->pkg_config_sysroot_dir = utility_util_get_config_value(profile_path, "PKG_CONFIG_SYSROOT_DIR", '=');
        profile->pkg_config_libdir = utility_util_get_config_value(profile_path, "PKG_CONFIG_LIBDIR", '=');
    } else {
        memset(&spec, 0, sizeof(spec));
        if (utility_psychic_parse_target_arch(profile_name, &spec) == 0 && spec.gnu_triplet) {
            profile->name = strdup(spec.gnu_triplet);
            profile->deb_host_arch = strdup(spec.deb_arch);
            profile->triplet = strdup(spec.gnu_triplet);
            utility_psychic_free_target_spec(&spec);
        } else {
            profile->name = strdup(profile_name);
            profile->triplet = strdup(profile_name);
            profile->deb_host_arch = strdup("amd64");
        }
    }

    if (!profile->sysroot) {
        char sysroot_buf[PATH_MAX];
        snprintf(sysroot_buf, sizeof(sysroot_buf), "/mnt/runepkg/%s", profile->name ? profile->name : profile_name);
        profile->sysroot = strdup(sysroot_buf);
    }

    return profile;
}

void omni_config_free_profile(TargetProfile *profile) {
    if (!profile) return;
    free(profile->name); free(profile->arch); free(profile->subarch);
    free(profile->abi); free(profile->float_type); free(profile->libc);
    free(profile->triplet); free(profile->deb_host_arch);
    free(profile->sysroot); free(profile->crosstools); free(profile->cross_bin);
    free(profile->cc); free(profile->cxx); free(profile->ld);
    free(profile->ar); free(profile->ranlib); free(profile->strip); free(profile->readelf);
    free(profile->cflags); free(profile->cxxflags); free(profile->ldflags);
    free(profile->pkg_config_sysroot_dir); free(profile->pkg_config_libdir);
    free(profile);
}

int omni_config_load_active_state(void) {
    char *state_path;
    char *at;

    state_path = omni_config_resolve_path("active_target.conf", 1);
    if (!state_path || !utility_util_file_exists(state_path)) {
        free(state_path);
        return -1;
    }

    if (g_active_state.active_target) free(g_active_state.active_target);
    if (g_active_state.active_triplet) free(g_active_state.active_triplet);
    if (g_active_state.active_sysroot) free(g_active_state.active_sysroot);
    if (g_active_state.active_crosstools) free(g_active_state.active_crosstools);

    g_active_state.active_target = utility_util_get_config_value(state_path, "ACTIVE_TARGET", '=');
    g_active_state.active_triplet = utility_util_get_config_value(state_path, "ACTIVE_TRIPLET", '=');
    g_active_state.active_sysroot = utility_util_get_config_value(state_path, "ACTIVE_SYSROOT", '=');
    g_active_state.active_crosstools = utility_util_get_config_value(state_path, "ACTIVE_CROSSTOOLS", '=');

    at = utility_util_get_config_value(state_path, "ACTIVATED_AT", '=');
    if (at) {
        g_active_state.activated_at = (int64_t)atol(at);
        free(at);
    }

    free(state_path);

    if (!s_cli_pinned_profile) {
        if (g_active_profile) {
            omni_config_free_profile(g_active_profile);
            g_active_profile = NULL;
        }

        if (g_active_state.active_target) {
            g_active_profile = omni_config_load_profile(g_active_state.active_target);
        }
    }

    return 0;
}

int omni_config_save_active_state(const TargetProfile *profile) {
    char *state_path;
    char tmp_path[PATH_MAX];
    FILE *f;

    state_path = omni_config_resolve_path("active_target.conf", 1);
    if (!state_path) return -1;

    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", state_path);

    f = fopen(tmp_path, "w");
    if (!f) {
        free(state_path);
        return -1;
    }

    if (profile) {
        fprintf(f, "ACTIVE_TARGET=%s\n", profile->name ? profile->name : "");
        fprintf(f, "ACTIVE_TRIPLET=%s\n", profile->triplet ? profile->triplet : "");
        fprintf(f, "ACTIVE_SYSROOT=%s\n", profile->sysroot ? profile->sysroot : "");
        fprintf(f, "ACTIVE_CROSSTOOLS=%s\n", profile->crosstools ? profile->crosstools : "");
        fprintf(f, "ACTIVATED_AT=%ld\n", (long)time(NULL));
    }

    fclose(f);

    if (rename(tmp_path, state_path) != 0) {
        unlink(tmp_path);
        free(state_path);
        return -1;
    }

    free(state_path);
    omni_config_load_active_state();
    return 0;
}

char *omni_config_resolve_path(const char *filename, int type) {
    const char *home = getenv("HOME");
    char *result = NULL;
    char *config_path = utility_get_config_file_path();

    if (config_path) {
        char *dir = strdup(config_path);
        char *config_dir = dirname(dir);

        if (access(config_dir, W_OK) == 0) {
            if (type == 1) {
                if (strcmp(filename, "config_registry") == 0) {
                    if (strcmp(config_dir, "/etc/runepkg") == 0)
                        result = strdup("/etc/runepkg/config_registry.txt");
                    else
                        result = utility_util_concat_path(config_dir, "config_registry.txt");
                } else if (strcmp(filename, "active_target.conf") == 0) {
                    if (strcmp(config_dir, "/etc/runepkg") == 0)
                        result = strdup("/etc/runepkg/active_target.conf");
                    else if (home && strcmp(config_dir, home) == 0)
                        result = utility_util_concat_path(home, ".utility_target.conf");
                    else
                        result = utility_util_concat_path(config_dir, "active_target.conf");
                }
            } else if (type == 2) {
                result = utility_util_concat_path(config_dir, "targets/");
            }
        }
        free(dir);
        free(config_path);
    }

    if (!result && home) {
        if (type == 1) {
            if (strcmp(filename, "config_registry") == 0)
                result = utility_util_concat_path(home, ".utility_config.registry");
            else if (strcmp(filename, "active_target.conf") == 0)
                result = utility_util_concat_path(home, ".utility_target.conf");
        } else if (type == 2) {
            result = utility_util_concat_path(home, ".utility_targets/");
        }
    }

    if (!result && type == 1) {
         if (strcmp(filename, "config_registry") == 0)
             result = strdup("/etc/runepkg/config_registry.txt");
         else if (strcmp(filename, "active_target.conf") == 0)
             result = strdup("/etc/runepkg/active_target.conf");
    } else if (!result && type == 2) {
         result = strdup("/etc/runepkg/targets/");
    }

    return result;
}

char *omni_config_get_registry_path(const char *preferred_config) {
    const char *home = getenv("HOME");
    (void)preferred_config;

    if (access("/etc/runepkg/config_registry.txt", R_OK) == 0) {
        return strdup("/etc/runepkg/config_registry.txt");
    }
    if (home) {
        return utility_util_concat_path(home, ".utility_config.registry");
    }
    return strdup("/etc/runepkg/config_registry.txt");
}

char *omni_config_find_in_registry(void) {
    char *registry_path = omni_config_get_registry_path(NULL);
    char cwd[PATH_MAX];
    char *found_config = NULL;
    FILE *f;
    char line[PATH_MAX * 2];

    if (!registry_path || !utility_util_file_exists(registry_path)) {
        free(registry_path);
        return NULL;
    }

    if (!getcwd(cwd, sizeof(cwd))) {
        free(registry_path);
        return NULL;
    }

    f = fopen(registry_path, "r");
    if (!f) {
        free(registry_path);
        return NULL;
    }

    while (fgets(line, sizeof(line), f)) {
        char *trimmed = utility_util_trim_whitespace(line);
        char *sep;
        if (trimmed[0] == '#' || trimmed[0] == '\0') continue;

        sep = strchr(trimmed, '=');
        if (sep) {
            char *reg_dir, *reg_config;
            size_t reg_dir_len;
            *sep = '\0';
            reg_dir = utility_util_trim_whitespace(trimmed);
            reg_config = utility_util_trim_whitespace(sep + 1);

            reg_dir_len = strlen(reg_dir);
            if (strcmp(cwd, reg_dir) == 0 ||
                (strncmp(cwd, reg_dir, reg_dir_len) == 0 && cwd[reg_dir_len] == '/')) {
                found_config = strdup(reg_config);
                break;
            }
        }
    }

    fclose(f);
    free(registry_path);
    return found_config;
}

void omni_config_register_directory(const char *config_path) {
    char *registry_path = omni_config_get_registry_path(config_path);
    char cwd[PATH_MAX];
    FILE *f;
    char **lines = NULL;
    int line_count = 0;
    char buffer[PATH_MAX * 2];
    int found = 0;
    int i;

    if (!registry_path || !config_path) {
        free(registry_path);
        return;
    }

    if (!getcwd(cwd, sizeof(cwd))) {
        free(registry_path);
        return;
    }

    utility_util_create_dir_recursive("/etc/runepkg", 0755);

    f = fopen(registry_path, "r");
    if (f) {
        while (fgets(buffer, sizeof(buffer), f)) {
            lines = (char **)realloc(lines, sizeof(char *) * (line_count + 1));
            lines[line_count++] = strdup(buffer);
        }
        fclose(f);
    }

    for (i = 0; i < line_count; i++) {
        char *trimmed = strdup(lines[i]);
        char *sep = strchr(trimmed, '=');
        if (sep) {
            char *reg_dir;
            *sep = '\0';
            reg_dir = utility_util_trim_whitespace(trimmed);
            if (strcmp(reg_dir, cwd) == 0) {
                free(lines[i]);
                snprintf(buffer, sizeof(buffer), "%s = %s\n", cwd, config_path);
                lines[i] = strdup(buffer);
                found = 1;
                free(trimmed);
                break;
            }
        }
        free(trimmed);
    }

    f = fopen(registry_path, "w");
    if (f) {
        for (i = 0; i < line_count; i++) {
            fputs(lines[i], f);
        }
        if (!found) {
            fprintf(f, "%s = %s\n", cwd, config_path);
        }
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }

    for (i = 0; i < line_count; i++) free(lines[i]);
    free(lines);
    free(registry_path);
}

char *utility_get_config_file_path(void) {
    char *env_config_path;
    const char *system_config_path = "/etc/runepkg/runepkgconfig";
    const char *home = getenv("HOME");

    /* 1. Environment Variable Override */
    env_config_path = getenv("RUNEPKG_CONFIG_PATH");
    if (!env_config_path) {
        env_config_path = getenv("UTILITY_CONFIG_PATH");
    }
    if (env_config_path && utility_util_file_exists(env_config_path)) {
        return strdup(env_config_path);
    }

    /* 2. Primary System Config File */
    if (utility_util_file_exists(system_config_path)) {
        return strdup(system_config_path);
    }

    /* 3. User Home Configuration Override */
    if (home) {
        char user_path[PATH_MAX];
        snprintf(user_path, sizeof(user_path), "%s/.runepkg.conf", home);
        if (utility_util_file_exists(user_path)) {
            return strdup(user_path);
        }
        snprintf(user_path, sizeof(user_path), "%s/.config/runepkg/runepkgconfig", home);
        if (utility_util_file_exists(user_path)) {
            return strdup(user_path);
        }
    }

    return NULL;
}

int omni_config_load(void) {
    char *config_file_path = utility_get_config_file_path();
    const char *home = getenv("HOME");
    char *saved_cli_profile = s_cli_pinned_profile ? strdup(s_cli_pinned_profile) : NULL;
    utility_tri_cfg_t l0_cfg;

    /* Layer 0 config stack (/etc/arch-utils/arch-utils-config + runepkgconfig overlay)
       seeds default debian_dir (/srv/lib/runepkg_dir/runepkg_db) and cache_dir. */
    utility_tri_cfg_load_stack(&l0_cfg, NULL, config_file_path, NULL, NULL);

    if (!config_file_path) {
        if (!home) {
            fprintf(stderr, "Error: HOME environment variable not set.\n");
            free(saved_cli_profile);
            return -1;
        }
        g_utility_base_dir = utility_util_concat_path(home, "runepkg_dir");
        g_control_dir = utility_util_concat_path(home, "runepkg_dir/control_dir");
        g_utility_db_dir = (l0_cfg.debian_dir[0] != '\0')
            ? strdup(l0_cfg.debian_dir)
            : utility_util_concat_path(home, "runepkg_dir/runepkg_db");
        g_install_dir_internal = utility_util_concat_path(home, "runepkg_dir/install_dir");
        g_system_install_root = strdup(g_install_dir_internal);
        sync_db_derived_paths();
        g_download_dir = utility_util_concat_path(g_utility_base_dir, "download_dir");
        g_build_dir = utility_util_concat_path(g_utility_base_dir, "build_dir");
        g_debs_dir = utility_util_concat_path(g_utility_base_dir, "debs");
        g_log_dir = utility_util_concat_path(g_utility_base_dir, "log_dir");
        g_md5_checks = 1;
    } else {
        char *cleanup_val, *md5_checks_val, *verify_sigs_val;
        omni_config_cleanup();
        g_utility_base_dir = utility_util_get_config_value(config_file_path, "runepkg_dir", '=');
        if (!g_utility_base_dir) {
            g_utility_base_dir = utility_util_get_config_value(config_file_path, "utility_dir", '=');
        }
        if (!g_utility_base_dir) {
            g_utility_base_dir = strdup("/srv/lib/runepkg_dir");
        }
        g_control_dir = utility_util_get_config_value(config_file_path, "control_dir", '=');
        if (!g_control_dir && g_utility_base_dir) {
            g_control_dir = utility_util_concat_path(g_utility_base_dir, "control_dir");
        }
        g_utility_db_dir = utility_util_get_config_value(config_file_path, "runepkg_db", '=');
        if (!g_utility_db_dir) {
            g_utility_db_dir = utility_util_get_config_value(config_file_path, "utility_db", '=');
        }
        if (!g_utility_db_dir && l0_cfg.debian_dir[0] != '\0') {
            g_utility_db_dir = strdup(l0_cfg.debian_dir);
        }
        g_install_dir_internal = utility_util_get_config_value(config_file_path, "install_dir", '=');
        if (!g_install_dir_internal) {
            g_install_dir_internal = strdup("/");
        }
        g_system_install_root = strdup(g_install_dir_internal);
        sync_db_derived_paths();
        g_download_dir = utility_util_get_config_value(config_file_path, "download_dir", '=');
        if (!g_download_dir && g_utility_base_dir) g_download_dir = utility_util_concat_path(g_utility_base_dir, "download_dir");
        g_build_dir = utility_util_get_config_value(config_file_path, "build_dir", '=');
        if (!g_build_dir && g_utility_base_dir) g_build_dir = utility_util_concat_path(g_utility_base_dir, "build_dir");
        g_debs_dir = utility_util_get_config_value(config_file_path, "target_deb", '=');
        if (!g_debs_dir && g_utility_base_dir) g_debs_dir = utility_util_concat_path(g_utility_base_dir, "debs");
        g_log_dir = utility_util_get_config_value(config_file_path, "log_dir", '=');
        if (!g_log_dir && g_utility_base_dir) g_log_dir = utility_util_concat_path(g_utility_base_dir, "log_dir");

        g_target_sysroot = utility_util_get_config_value(config_file_path, "target_sysroot", '=');
        if (!g_target_sysroot) {
            g_target_sysroot = utility_util_get_config_value(config_file_path, "target_install_dir", '=');
        }
        g_target_install_dir = g_target_sysroot; /* Sync legacy alias */

        g_target_arch = utility_util_get_config_value(config_file_path, "target_arch", '=');
        g_dpkg_host = utility_util_get_config_value(config_file_path, "dpkg_host", '=');

        cleanup_val = utility_util_get_config_value(config_file_path, "cleanup", '=');
        md5_checks_val = utility_util_get_config_value(config_file_path, "md5_checks", '=');
        verify_sigs_val = utility_util_get_config_value(config_file_path, "gpg_check", '=');
        g_cleanup_extract_dirs = utility_util_parse_yes_no(cleanup_val, 1);
        g_md5_checks = utility_util_parse_yes_no(md5_checks_val, 1);
        g_verify_signatures = utility_util_parse_yes_no(verify_sigs_val, 1);
        free(cleanup_val); free(md5_checks_val); free(verify_sigs_val);
        omni_config_load_sources(config_file_path);
    }

    if (saved_cli_profile) {
        s_cli_pinned_profile = saved_cli_profile;
        omni_config_activate_profile(s_cli_pinned_profile);
        if (g_system_install_root && g_target_sysroot) {
            free(g_system_install_root);
            g_system_install_root = strdup(g_target_sysroot);
        }
    } else {
        /* When --target is omitted on CLI, reset and plunge target state clean to host baseline */
        omni_config_reset_target_context(0);
        if (g_install_dir_internal && strcmp(g_install_dir_internal, "/") != 0) {
            char alt_db[PATH_MAX];
            normalize_and_get_db_dir(g_install_dir_internal, alt_db, sizeof(alt_db));
            utility_util_free_and_null(&g_utility_db_dir);
            g_utility_db_dir = strdup(alt_db);
        }
        omni_config_get_effective_db_dir();
    }

    free(config_file_path);
    return 0;
}

void omni_config_reset_target_context(int verbose) {
    utility_util_free_and_null(&g_target_sysroot);
    g_target_install_dir = NULL;
    utility_util_free_and_null(&g_target_arch);

    utility_util_free_and_null(&g_system_install_root);
    if (g_install_dir_internal && g_install_dir_internal[0] != '\0') {
        g_system_install_root = strdup(g_install_dir_internal);
    } else {
        g_system_install_root = strdup("/");
    }

    utility_antimatter_plunger(verbose);
}

void omni_config_cleanup(void) {
    utility_util_free_and_null(&s_cli_pinned_profile);
    utility_util_free_and_null(&g_utility_base_dir);
    utility_util_free_and_null(&g_control_dir);
    utility_util_free_and_null(&g_utility_db_dir);
    utility_util_free_and_null(&g_install_dir_internal);
    utility_util_free_and_null(&g_system_install_root);
    utility_util_free_and_null(&g_pkglist_txt_path);
    utility_util_free_and_null(&g_pkglist_bin_path);
    utility_util_free_and_null(&g_utility_lists_dir);
    utility_util_free_and_null(&g_download_dir);
    utility_util_free_and_null(&g_build_dir);
    utility_util_free_and_null(&g_debs_dir);
    utility_util_free_and_null(&g_log_dir);
    utility_util_free_and_null(&g_target_sysroot);
    g_target_install_dir = NULL;
    utility_util_free_and_null(&g_target_arch);
    utility_util_free_and_null(&g_dpkg_host);

    if (g_sources) {
        int i;
        for (i = 0; i < g_sources_count; i++) {
            if (g_sources[i]) {
                free(g_sources[i]->type); free(g_sources[i]->url);
                free(g_sources[i]->suite); free(g_sources[i]->components);
                free(g_sources[i]);
            }
        }
        free(g_sources); g_sources = NULL; g_sources_count = 0;
    }

    utility_util_free_and_null(&g_active_state.active_target);
    utility_util_free_and_null(&g_active_state.active_triplet);
    utility_util_free_and_null(&g_active_state.active_sysroot);
    utility_util_free_and_null(&g_active_state.active_crosstools);

    if (g_active_profile) {
        omni_config_free_profile(g_active_profile);
        g_active_profile = NULL;
    }
}

void omni_config_load_sources(const char *filepath) {
    FILE *file = fopen(filepath, "r");
    char line[PATH_MAX * 2];
    if (!file) return;
    while (fgets(line, sizeof(line), file)) {
        char *trimmed = utility_util_trim_whitespace(line);
        if (strncmp(trimmed, "deb ", 4) == 0 || strncmp(trimmed, "deb-src ", 8) == 0) {
            char *type = NULL, *url = NULL, *suite = NULL, *components = NULL;
            char *token = strtok(trimmed, " \t");
            if (token) type = strdup(token);
            token = strtok(NULL, " \t");
            if (token) url = strdup(token);
            token = strtok(NULL, " \t");
            if (token) suite = strdup(token);
            components = strtok(NULL, "");
            if (components) components = strdup(utility_util_trim_whitespace(components));

            if (type && url && suite) {
                g_sources = (RuneSource **)realloc(g_sources, sizeof(RuneSource *) * (g_sources_count + 1));
                g_sources[g_sources_count] = (RuneSource *)calloc(1, sizeof(RuneSource));
                g_sources[g_sources_count]->type = type;
                g_sources[g_sources_count]->url = url;
                g_sources[g_sources_count]->suite = suite;
                g_sources[g_sources_count]->components = components;
                g_sources_count++;
            } else {
                free(type); free(url); free(suite); free(components);
            }
        }
    }
    fclose(file);
}

void utility_init_paths(void) {
    utility_util_log_verbose("Initializing runepkg paths from config...\n");
    if (omni_config_load() != 0) {
        fprintf(stderr, "Error: Failed to load runepkg configuration. Exiting.\n");
        exit(EXIT_FAILURE);
    }
    omni_config_load_active_state();

    if (!g_utility_base_dir || !g_control_dir || !g_utility_db_dir || !g_install_dir_internal) {
        fprintf(stderr, "Error: Critical path variables are NULL. Exiting.\n");
        omni_config_cleanup();
        exit(EXIT_FAILURE);
    }

    if (!utility_util_file_exists(g_utility_base_dir)) {
        if (utility_util_create_dir_recursive(g_utility_base_dir, 0755) != 0) {
            fprintf(stderr, "Error: Failed to create base directory %s\n", g_utility_base_dir);
            omni_config_cleanup(); exit(EXIT_FAILURE);
        }
    }
    if (!utility_util_file_exists(g_control_dir)) utility_util_create_dir_recursive(g_control_dir, 0755);
    if (!utility_util_file_exists(g_utility_db_dir)) utility_util_create_dir_recursive(g_utility_db_dir, 0755);
    if (g_utility_lists_dir && !utility_util_file_exists(g_utility_lists_dir)) {
        utility_util_create_dir_recursive(g_utility_lists_dir, 0755);
    }
    if (g_download_dir && !utility_util_file_exists(g_download_dir)) utility_util_create_dir_recursive(g_download_dir, 0755);
    if (g_build_dir && !utility_util_file_exists(g_build_dir)) utility_util_create_dir_recursive(g_build_dir, 0755);
    if (g_debs_dir && !utility_util_file_exists(g_debs_dir)) utility_util_create_dir_recursive(g_debs_dir, 0755);
    if (g_log_dir && !utility_util_file_exists(g_log_dir)) utility_util_create_dir_recursive(g_log_dir, 0755);
}

/*
 * omni_config_resolve_usr_merge_path:
 *   Canonicalizes relative package extraction path through usr-merge directory
 *   symlinks (/lib64 -> usr/lib64, /bin -> usr/bin) while strictly anchoring
 *   destination paths under sysroot when sysroot is non-NULL and non-"/".
 */
int omni_config_resolve_usr_merge_path(
    const char *sysroot,
    const char *rel_path,
    char *out_real_path,
    size_t out_size
) {
    char canon_path[PATH_MAX];
    if (!rel_path || !out_real_path || out_size == 0) {
        return -1;
    }

    /* Canonicalize path through Usr-Merge symlinks */
    utility_util_canonicalize_usrmerge_path(rel_path, canon_path, sizeof(canon_path));

    /* Ensure path is strictly anchored under sysroot when sysroot is non-empty and non-"/" */
    if (sysroot && sysroot[0] != '\0' && strcmp(sysroot, "/") != 0) {
        if (canon_path[0] == '/') {
            snprintf(out_real_path, out_size, "%s%s", sysroot, canon_path);
        } else {
            snprintf(out_real_path, out_size, "%s/%s", sysroot, canon_path);
        }
    } else {
        snprintf(out_real_path, out_size, "%s", canon_path);
    }

    return 0;
}

