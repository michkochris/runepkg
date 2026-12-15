/******************************************************************************
- Filename:    utility_cpp_ffi.h
- Author:      <michkochris@gmail.com>
- Date:        2026-08-29
- Description: Master C/C++ FFI Header & Extended Engine Declarations
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_CPP_FFI_H
#define UTILITY_CPP_FFI_H

#include <stddef.h>
#include "utility_portable.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* Security Perimeter & Cryptographic Trust Declarations                       */
/* -------------------------------------------------------------------------- */

int utility_security_verify_sha256(const char *filepath, const char *expected_hash);
int utility_security_verify_sha512(const char *filepath, const char *expected_hash);
int utility_security_verify_gpg(const char *filepath, const char *keyring_path);
int utility_security_sanitize_path(const char *base_dir, const char *entry_path, char *out_buf, size_t max_len);
int utility_security_apply_rlimits(size_t max_bytes, size_t max_files);
int utility_security_drop_privileges(const char *username);
int utility_security_drop_privileges_for_worker(const char *username);
int utility_security_is_root(void);

/* -------------------------------------------------------------------------- */
/* Extended C++ Utility Bridge Declarations                                   */
/* -------------------------------------------------------------------------- */

char** utility_util_cpp_split_string(const char *str, char delim, int *count_out);
void utility_util_cpp_free_string_array(char **arr, int count);
char* utility_util_cpp_read_file(const char *filepath);
int utility_util_cpp_exec_cmd(const char *cmd, char **output_out);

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
/* Core Engine Availability & System Ingestion                                */
/* -------------------------------------------------------------------------- */

int utility_cpp_ffi_available(void);

/* -------------------------------------------------------------------------- */
/* Repository Synchronization & Inspection                                    */
/* -------------------------------------------------------------------------- */

int utility_update(void);
int utility_upgrade(void);
int utility_repo_search(const char *query);
int utility_repo_info(const char *pkg_name);
int utility_repo_package_exists(const char *pkg_name);
char* utility_repo_get_candidate_version(const char *pkg_name);
char* utility_repo_find_source_for_binary(const char *bin_pkg_name);
char* utility_repo_get_source_build_depends(const char *src_pkg_name);

/* -------------------------------------------------------------------------- */
/* Binary Package Fetching & Installation                                     */
/* -------------------------------------------------------------------------- */

int utility_repo_install(const char *pkg_name);
int utility_repo_install_multiple(const char **pkg_names, int count);
char* utility_repo_download(const char *pkg_name, bool recursive);
int utility_repo_download_multiple(const char **pkg_names, int count, bool recursive);
int utility_repo_build_depends_download(const char *pkg_name);
int utility_repo_build_depends_download_multiple(const char **pkg_names, int count);

/* -------------------------------------------------------------------------- */
/* Source Package Operations & Tree Unpacking                                 */
/* -------------------------------------------------------------------------- */

int utility_repo_source_download(const char *pkg_name);
int utility_repo_source_download_multiple(const char **pkg_names, int count);
int utility_repo_source_depends_download(const char *pkg_name);
int utility_repo_source_depends_download_multiple(const char **pkg_names, int count);
int utility_repo_source_build_depends_download(const char *pkg_name);
int utility_repo_source_build_depends_download_multiple(const char **pkg_names, int count);

/* -------------------------------------------------------------------------- */
/* Dependency Graph Harvester & Target Plan Resolver                          */
/* -------------------------------------------------------------------------- */

int utility_resolver_harvest_graph(const char *sources_dir, const char *out_db_path);
int utility_resolver_resolve_target(const char *pkg_name, RuneTargetPlan **out_plan);
int utility_resolver_get_install_plan(const char *pkg_name, RuneTargetPlan **out_plan);
int utility_resolver_get_install_plan_multiple(const char **pkg_names, int count, RuneTargetPlan **out_plan);
void utility_resolver_free_plan(RuneTargetPlan *plan);
int utility_resolver_dump_tree(const char *pkg_name);
int utility_resolver_dump_build_tree(const char *pkg_name);
int utility_resolver_dump_cross_tree(const char *pkg_name, const char *target_arch);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_CPP_FFI_H */
