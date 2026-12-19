/******************************************************************************
- Filename:    omni_config.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Configuration declarations and global path structures for omnivault
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef OMNI_CONFIG_H
#define OMNI_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#include "utility_portable.h"
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* --- Global Path Variables Declarations --- */

extern char *g_utility_base_dir;
extern char *g_control_dir;
extern char *g_utility_db_dir;
extern char *g_omni_db_dir;
extern char *g_install_dir_internal;
extern char *g_system_install_root;
extern char *g_pkglist_txt_path;
extern char *g_pkglist_bin_path;
extern char *g_utility_lists_dir;
extern char *g_download_dir;
extern char *g_build_dir;
extern char *g_debs_dir;
extern char *g_log_dir;
extern char *g_target_sysroot;
extern char *g_target_install_dir; /* Legacy alias for g_target_sysroot */
extern char *g_target_arch;
extern char *g_dpkg_host;
extern int g_md5_checks;
extern int g_verify_signatures;

extern int g_cleanup_extract_dirs;
extern int g_auto_confirm_deps;
extern int g_auto_confirm_siblings;
extern int g_asked_siblings;
extern int g_completion_mode;
extern int g_batch_mode;
extern int g_bootstrap_mode;
extern struct utility_hash_table *g_batch_planned_packages;

/* --- Target Profile & Active State --- */

typedef struct {
    char *name;
    char *arch;
    char *subarch;
    char *abi;
    char *float_type;
    char *libc;
    char *triplet;
    char *deb_host_arch;

    char *sysroot;
    char *crosstools;
    char *cross_bin;

    char *cc;
    char *cxx;
    char *ld;
    char *ar;
    char *ranlib;
    char *strip;
    char *readelf;
    char *cflags;
    char *cxxflags;
    char *ldflags;
    char *pkg_config_sysroot_dir;
    char *pkg_config_libdir;
} TargetProfile;

typedef struct {
    char *active_target;
    char *active_triplet;
    char *active_sysroot;
    char *active_crosstools;
    int64_t activated_at;
} ActiveState;

extern ActiveState g_active_state;
extern TargetProfile *g_active_profile;

/* --- Source Configuration --- */

typedef struct {
    char *type;       /* "deb" or "deb-src" */
    char *url;
    char *suite;
    char *components; /* Space-separated list */
} RuneSource;

extern RuneSource **g_sources;
extern int g_sources_count;

/* --- Function Prototypes --- */

void utility_init_paths(void);
int omni_config_load(void);
void omni_config_cleanup(void);
char *utility_get_config_file_path(void);

char *omni_config_resolve_path(const char *filename, int type);
TargetProfile *omni_config_load_profile(const char *profile_name);
void omni_config_free_profile(TargetProfile *profile);
int omni_config_save_active_state(const TargetProfile *profile);
int omni_config_load_active_state(void);

/* Managed Pointer & Path Helper Prototypes */
const char *omni_config_get_effective_db_dir(void);
int omni_config_get_profile_paths(const char *profile_name, char *out_sysroot, size_t sysroot_sz, char *out_db_dir, size_t db_sz);
void utility_init_paths(void);
char *utility_get_config_file_path(void);
void utility_config_cleanup(void);

#define omni_config_init_paths utility_init_paths
#define omni_config_get_config_file_path utility_get_config_file_path
#define omni_config_cleanup utility_config_cleanup
int omni_config_provision_target_sysroot_config(const char *sysroot_path, const TargetProfile *profile);
int omni_config_activate_profile(const char *profile_name);
const char *omni_config_resolve_target(const char *cli_target);
void omni_config_reset_target_context(int verbose);

/* Resolves relative archive path through usr-merge directory symlinks safely with sysroot anchoring */
int omni_config_resolve_usr_merge_path(
    const char *sysroot,
    const char *rel_path,
    char *out_real_path,
    size_t out_size
);

#define utility_config_resolve_path omni_config_resolve_path
#define utility_config_get_effective_db_dir omni_config_get_effective_db_dir
#define utility_config_get_profile_paths omni_config_get_profile_paths
#define utility_config_activate_profile omni_config_activate_profile
#define g_omni_db_dir g_utility_db_dir
#define g_utility_db_dir g_utility_db_dir
#define g_utility_base_dir g_utility_base_dir

#ifdef __cplusplus
}
#endif

#endif /* OMNI_CONFIG_H */
