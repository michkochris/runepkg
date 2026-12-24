/******************************************************************************
- Filename:    runepkg_ext_compat.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Internal Tier 2 C++ FFI compatibility bridge onto Tier 1 C89 core
               and zero-dependency Layer 0 libarchutils.a.
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_COMPAT_HPP
#define RUNEPKG_EXT_COMPAT_HPP

/* Include Layer 0 & Tier 1 C89 headers BEFORE runepkg_ffi.h to avoid alias
   collisions (e.g. utility_net.h's utility_repo_download_multiple). */
extern "C" {
#include "utility_portable.h"
#include "utility_defensive.h"
#include "utility_matter.h"
#include "utility_config.h"
#include "utility_stream.h"
#include "utility_net.h"
#include "utility_digestion.h"
#include "utility_rawmatter.h"
#include "utility_fluxmatter.h"
#include "utility_submatter.h"
#include "utility_neomatter.h"
#include "utility_voidmatter.h"
#include "utility_antimatter.h"
#include "utility_psychic.h"
#include "runepkg_config.h"
#include "runepkg_storage.h"
#include "runepkg_state.h"
#include "runepkg_completion.h"
#include "utility_hashtable.h"
#include "utility_package.h"
#include "runepkg_util.h"
#include "runepkg_handle.h"
#include "runepkg_install.h"
#include "runepkg_crypto.h"
#include "runepkg_host.h"

/* Additional C89 symbols defined in utility_psychic.c / utility_utilities.c */
int utility_psychic_parse_qualifier(const char *pkg_spec, char **out_pkg_name, char **out_qualifier);
void utility_util_free_dependency(utility_tri_pkg_dep_t *dep);
}

#include "runepkg_ffi.h"

/* --- Canonical C89 Global Variable Aliases --- */
#define g_runepkg_base_dir                 g_utility_base_dir
#define g_runepkg_db_dir                   g_utility_db_dir
#define g_runepkg_lists_dir                g_utility_lists_dir
#define runepkg_main_hash_table            utility_main_hash_table

/* --- Lifecycle & Config Aliases --- */
#define runepkg_init                       utility_init
#define runepkg_cleanup                    utility_cleanup
#define runepkg_config_get_effective_db_dir omni_config_get_effective_db_dir
#define runepkg_config_activate_profile    omni_config_activate_profile

/* --- Storage & Hash & Package Aliases --- */
#define runepkg_hash_node_t                utility_hash_node_t
#define runepkg_hash_search                utility_hash_search
#define runepkg_hash_add_package           utility_hash_add_package
#define runepkg_hash_clear_table           utility_hash_clear_table
#define runepkg_pack_init_package_info     utility_pack_init_package_info
#define runepkg_pack_free_package_info     utility_pack_free_package_info
#define runepkg_storage_read_package_info  omni_storage_read_package_info
#define runepkg_storage_build_autocomplete_index omni_storage_build_autocomplete_index
#define runepkg_storage_check_conflict     omni_storage_check_conflict
#define runepkg_install_batch_item         utility_install_batch_item
#define runepkg_completion_get_repo_suggestions utility_completion_get_repo_suggestions

/* --- Host, Crypto, Antimatter, Psychic Aliases --- */
#define runepkg_host_get_architecture      utility_host_get_architecture
#define runepkg_host_sync                  utility_host_sync
#define runepkg_crypto_is_enabled          utility_crypto_is_enabled
#define runepkg_antimatter_purge           utility_antimatter_purge

#define RunePkgTargetSpec                  utility_target_spec_t
#define RunePkgMultiArchMode               utility_multiarch_mode_t
#define RUNEPKG_MA_NONE                    UTILITY_MA_NONE
#define RUNEPKG_MA_SAME                    UTILITY_MA_SAME
#define RUNEPKG_MA_FOREIGN                 UTILITY_MA_FOREIGN
#define RUNEPKG_MA_ALLOWED                 UTILITY_MA_ALLOWED
#define RUNEPKG_MA_NO                      UTILITY_MA_NO
#define runepkg_psychic_parse_target_arch  utility_psychic_parse_target_arch
#define runepkg_psychic_free_target_spec   utility_psychic_free_target_spec
#define runepkg_psychic_normalize_deb_arch utility_psychic_normalize_deb_arch
#define runepkg_psychic_parse_multiarch_mode utility_psychic_parse_multiarch_mode
#define runepkg_psychic_is_multiarch_satisfied utility_psychic_is_multiarch_satisfied
#define runepkg_psychic_parse_qualifier    utility_psychic_parse_qualifier
#define runepkg_psychic_inject_matryoshka_essentials utility_psychic_inject_matryoshka_essentials

/* --- FSM / Logging / Utilities Aliases --- */
#define RUNEPKG_STATE_IDLE                 UTILITY_STATE_IDLE
#define RUNEPKG_STATE_PREPARING            UTILITY_STATE_PREPARING
#define RUNEPKG_STATE_ROLLBACK             UTILITY_STATE_ROLLBACK
#define RUNEPKG_STATE_CLEANUP              UTILITY_STATE_CLEANUP
#define RUNEPKG_STATE_FAILED               UTILITY_STATE_FAILED
#define runepkg_fsm_init                   omni_fsm_init
#define runepkg_fsm_transition             omni_fsm_transition
#define runepkg_log_write                  utility_log_write
#define runepkg_log_fail                   utility_log_fail
#define runepkg_log_verbose                utility_log_verbose

#define runepkg_util_log_verbose           utility_util_log_verbose
#define runepkg_util_file_exists           utility_util_file_exists
#define runepkg_util_is_directory          utility_util_is_directory
#define runepkg_util_create_dir_recursive  utility_util_create_dir_recursive
#define runepkg_util_compare_versions      utility_util_compare_versions
#define runepkg_util_check_version_constraint utility_util_check_version_constraint
#define runepkg_util_find_version_separator utility_util_find_version_separator
#define runepkg_util_trim_whitespace       utility_util_trim_whitespace
#define runepkg_util_safe_strncpy          utility_util_safe_strncpy
#define runepkg_util_get_terminal_width    utility_util_get_terminal_width
#define runepkg_util_format_size           utility_util_format_size
#define runepkg_util_print_columns         utility_util_print_columns
#define runepkg_util_create_deb            utility_util_create_deb
#define runepkg_util_execute_command_silent utility_util_execute_command_silent
#define runepkg_util_execute_command_telemetry utility_util_execute_command_telemetry
#define runepkg_util_free_dependency       utility_util_free_dependency
#define parse_depends_with_constraints     utility_tri_pkg_dep_parse

/* --- Layer 0 Matter / Archive / Codec Aliases --- */
#define runepkg_matter_status_t            utility_matter_status_t
#define RUNEPKG_MATTER_OK                  UTILITY_MATTER_OK
#define runepkg_format_t                   utility_format_t
#define RUNEPKG_FMT_UNKNOWN                UTILITY_FMT_UNKNOWN
#define RUNEPKG_FMT_RAW                    UTILITY_FMT_RAW
#define RUNEPKG_FMT_GZIP                   UTILITY_FMT_GZIP
#define RUNEPKG_FMT_XZ                     UTILITY_FMT_XZ
#define RUNEPKG_FMT_ZSTD                   UTILITY_FMT_ZSTD
#define runepkg_stream_t                   utility_stream_t
#define runepkg_raw_fd_ctx_t               utility_raw_fd_ctx_t
#define runepkg_flux_opts_t                utility_flux_opts_t
#define runepkg_tar_opts_t                 utility_tar_opts_t
#define runepkg_mkdir_opts_t               utility_mkdir_opts_t
#define runepkg_rm_opts_t                  utility_rm_opts_t
#define runepkg_cp_opts_t                  utility_cp_opts_t
#define runepkg_rawmatter_init_fd_stream   utility_rawmatter_init_fd_stream
#define runepkg_rawmatter_close            utility_rawmatter_close
#define runepkg_fluxmatter_format_from_name utility_fluxmatter_format_from_name
#define runepkg_fluxmatter_open_decompress utility_fluxmatter_open_decompress
#define runepkg_fluxmatter_decompress_stream utility_fluxmatter_decompress_stream
#define runepkg_submatter_extract_to_dir   utility_submatter_extract_to_dir
#define runepkg_neomatter_mkdir            utility_neomatter_mkdir
#define runepkg_neomatter_copy_tree        utility_neomatter_copy_tree
#define runepkg_voidmatter_remove          utility_voidmatter_remove

#endif /* RUNEPKG_EXT_COMPAT_HPP */
