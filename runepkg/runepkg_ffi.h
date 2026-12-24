/******************************************************************************
- Filename:    runepkg_ffi.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Clean Tier 1 (ANSI C89) <-> Tier 2 (C++ Extended) FFI Boundary.
               Tier 1 (`make runepkg`) compiles cleanly without this layer
               linked; Tier 2 (`make all`) defines RUNEPKG_EXTENDED_FFI and
               ENABLE_CPP_FFI and implements these entry points on top of
               zero-dependency Layer 0 `libarchutils.a`.
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_FFI_H
#define RUNEPKG_FFI_H

#include <stddef.h>
#include "utility_portable.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* Security Perimeter & Cryptographic Trust (Layer 0 libarchutils.a backed)   */
/* -------------------------------------------------------------------------- */

int runepkg_security_verify_sha256(const char *filepath, const char *expected_hash);
int runepkg_security_verify_sha512(const char *filepath, const char *expected_hash);
int runepkg_security_verify_gpg(const char *filepath, const char *keyring_path);
int runepkg_security_sanitize_path(const char *base_dir, const char *entry_path, char *out_buf, size_t max_len);
int runepkg_security_apply_rlimits(size_t max_bytes, size_t max_files);
int runepkg_security_drop_privileges(const char *username);
int runepkg_security_drop_privileges_for_worker(const char *username);
int runepkg_security_is_root(void);

/* -------------------------------------------------------------------------- */
/* Extended C++ Utility Bridge Declarations                                   */
/* -------------------------------------------------------------------------- */

char **runepkg_util_cpp_split_string(const char *str, char delim, int *count_out);
void   runepkg_util_cpp_free_string_array(char **arr, int count);
char  *runepkg_util_cpp_read_file(const char *filepath);
int    runepkg_util_cpp_exec_cmd(const char *cmd, char **output_out);

/* -------------------------------------------------------------------------- */
/* Rune Dependency Resolver & Graph Harvester Types                           */
/* -------------------------------------------------------------------------- */

typedef struct RuneTargetNode {
    char *package_name;
    char *version;
    char *arch;
    char *source_name;              /* For source: pkg name; For binary: .deb filename */
    char *binary_filename;          /* Path relative to repo root */
    size_t download_size;
    char **target_build_depends;    /* Pruned Tier 3 C/C++ libraries only */
    int target_build_depends_count;
    char **host_tools_required;     /* Tier 0/2 host tools (make, autoconf, etc.) */
    int host_tools_count;
} RuneTargetNode;

typedef struct RuneTargetPlan {
    RuneTargetNode *nodes;
    int node_count;
} RuneTargetPlan;

/* -------------------------------------------------------------------------- */
/* Core Engine Availability & Repository Operations                           */
/* -------------------------------------------------------------------------- */

int   runepkg_cpp_ffi_available(void);

int   runepkg_ext_update(void);
int   runepkg_ext_upgrade(void);
int   runepkg_repo_search(const char *query);
int   runepkg_repo_info(const char *pkg_name);
int   runepkg_repo_package_exists(const char *pkg_name);
char *runepkg_repo_get_candidate_version(const char *pkg_name);
char *runepkg_repo_find_source_for_binary(const char *bin_pkg_name);
char *runepkg_repo_get_source_build_depends(const char *src_pkg_name);

/* -------------------------------------------------------------------------- */
/* Binary Package Fetching & Installation                                     */
/* -------------------------------------------------------------------------- */

int   runepkg_repo_install(const char *pkg_name);
int   runepkg_repo_install_multiple(const char **pkg_names, int count);
char *runepkg_repo_download(const char *pkg_name, int recursive);
int   runepkg_repo_download_multiple(const char **pkg_names, int count, int recursive);
int   runepkg_repo_build_depends_download(const char *pkg_name);
int   runepkg_repo_build_depends_download_multiple(const char **pkg_names, int count);

/* -------------------------------------------------------------------------- */
/* Source Package Operations & Tree Unpacking (used by runas & runepkg)       */
/* -------------------------------------------------------------------------- */

int   runepkg_repo_source_download(const char *pkg_name);
int   runepkg_repo_source_download_multiple(const char **pkg_names, int count);
int   runepkg_repo_source_depends_download(const char *pkg_name);
int   runepkg_repo_source_depends_download_multiple(const char **pkg_names, int count);
int   runepkg_repo_source_build_depends_download(const char *pkg_name);
int   runepkg_repo_source_build_depends_download_multiple(const char **pkg_names, int count);

/* -------------------------------------------------------------------------- */
/* Dependency Graph Harvester & Target Plan Resolver                          */
/* -------------------------------------------------------------------------- */

int   runepkg_resolver_harvest_graph(const char *sources_dir, const char *out_db_path);
int   runepkg_resolver_resolve_target(const char *pkg_name, RuneTargetPlan **out_plan);
int   runepkg_resolver_get_install_plan(const char *pkg_name, RuneTargetPlan **out_plan);
int   runepkg_resolver_get_install_plan_multiple(const char **pkg_names, int count, RuneTargetPlan **out_plan);
void  runepkg_resolver_free_plan(RuneTargetPlan *plan);
int   runepkg_resolver_dump_tree(const char *pkg_name);
int   runepkg_resolver_dump_build_tree(const char *pkg_name);
int   runepkg_resolver_dump_cross_tree(const char *pkg_name, const char *target_arch);

/* -------------------------------------------------------------------------- */
/* Compatibility Aliases for Shared Omnivault Callers                         */
/* -------------------------------------------------------------------------- */

#define utility_security_verify_sha256             runepkg_security_verify_sha256
#define utility_security_verify_sha512             runepkg_security_verify_sha512
#define utility_security_verify_gpg                runepkg_security_verify_gpg
#define utility_security_sanitize_path             runepkg_security_sanitize_path
#define utility_security_apply_rlimits             runepkg_security_apply_rlimits
#define utility_security_drop_privileges           runepkg_security_drop_privileges
#define utility_security_drop_privileges_for_worker runepkg_security_drop_privileges_for_worker
#define utility_security_is_root                   runepkg_security_is_root

#define utility_util_cpp_split_string              runepkg_util_cpp_split_string
#define utility_util_cpp_free_string_array         runepkg_util_cpp_free_string_array
#define utility_util_cpp_read_file                 runepkg_util_cpp_read_file
#define utility_util_cpp_exec_cmd                  runepkg_util_cpp_exec_cmd

#define utility_cpp_ffi_available                  runepkg_cpp_ffi_available
#define utility_upgrade                            runepkg_ext_upgrade
#define utility_repo_search                        runepkg_repo_search
#define utility_repo_info                          runepkg_repo_info
#define utility_repo_package_exists                runepkg_repo_package_exists
#define utility_repo_get_candidate_version         runepkg_repo_get_candidate_version
#define utility_repo_find_source_for_binary        runepkg_repo_find_source_for_binary
#define utility_repo_get_source_build_depends      runepkg_repo_get_source_build_depends

#define utility_repo_install                       runepkg_repo_install
#define utility_repo_install_multiple              runepkg_repo_install_multiple
#define utility_repo_download                      runepkg_repo_download
#define utility_repo_download_multiple             runepkg_repo_download_multiple
#define utility_repo_build_depends_download        runepkg_repo_build_depends_download
#define utility_repo_build_depends_download_multiple runepkg_repo_build_depends_download_multiple

#define utility_repo_source_download               runepkg_repo_source_download
#define utility_repo_source_download_multiple      runepkg_repo_source_download_multiple
#define utility_repo_source_depends_download       runepkg_repo_source_depends_download
#define utility_repo_source_depends_download_multiple runepkg_repo_source_depends_download_multiple
#define utility_repo_source_build_depends_download runepkg_repo_source_build_depends_download
#define utility_repo_source_build_depends_download_multiple runepkg_repo_source_build_depends_download_multiple

#define utility_resolver_harvest_graph             runepkg_resolver_harvest_graph
#define utility_resolver_resolve_target            runepkg_resolver_resolve_target
#define utility_resolver_get_install_plan          runepkg_resolver_get_install_plan
#define utility_resolver_get_install_plan_multiple runepkg_resolver_get_install_plan_multiple
#define utility_resolver_free_plan                 runepkg_resolver_free_plan
#define utility_resolver_dump_tree                 runepkg_resolver_dump_tree
#define utility_resolver_dump_build_tree           runepkg_resolver_dump_build_tree
#define utility_resolver_dump_cross_tree           runepkg_resolver_dump_cross_tree

#ifdef __cplusplus
}
#endif

#endif /* RUNEPKG_FFI_H */
