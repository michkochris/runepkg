/******************************************************************************
- Filename:    utility_antimatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Pure C89 Decontamination Chamber Gateway & Anti-Matter Shield
               (zero extern global leaks; explicit config/context parameters).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_ANTIMATTER_H
#define UTILITY_ANTIMATTER_H

#include <stddef.h>
#include "utility_portable.h"
#include "utility_matter.h"
#include "utility_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UTILITY_DECON_OK                =  0,
    UTILITY_DECON_ERR_ARCH_MISMATCH = -1,
    UTILITY_DECON_ERR_BOUNDARY      = -2,
    UTILITY_DECON_ERR_ENV           = -3
} utility_decon_status_t;
#define UTILITY_DECON_OK UTILITY_DECON_OK

typedef struct {
    char host_arch[64];
    char target_arch[64];
    char sysroot[PATH_MAX];
    int  is_cross_target;
    int  is_usr_merged;
    int  dpkg_status_present;
} utility_decon_ctx_t;

/* Explicit decoupled target-state context (replaces legacy extern char *g_* globals) */
typedef struct {
    char       **target_sysroot;
    char       **target_install_dir;
    char       **target_arch;
    char       **dpkg_host;
    char       **system_install_root;
    const char  *install_dir_internal;
} utility_antimatter_state_t;

extern utility_decon_ctx_t g_env_info;

utility_decon_status_t utility_antimatter_probe_environment(
    const char          *root,
    utility_decon_ctx_t *out_info
);

utility_decon_status_t utility_antimatter_validate_deb_meta(
    utility_exec_mode_t  mode,
    const char          *expected_arch,
    const char          *pkg_arch
);

utility_decon_status_t utility_antimatter_validate_payload(
    utility_exec_mode_t  mode,
    const unsigned char *header_buf,
    unsigned long        buf_len
);

/* Explicit target-arch-aware ELF payload gate (checks both HOST and TARGET modes) */
utility_decon_status_t utility_antimatter_validate_payload_arch(
    utility_exec_mode_t  mode,
    const char          *expected_arch,
    const unsigned char *header_buf,
    unsigned long        buf_len
);

utility_decon_status_t utility_antimatter_assert_boundary(
    const char *jail_root,
    const char *target_path,
    const char *symlink_target
);

utility_decon_status_t utility_antimatter_shield_check(
    const char *sysroot,
    const char *pkg_name,
    int         force_mode
);

int utility_antimatter_is_core_package(const char *pkg_name);

/* Pure Layer 0 config-driven & context-driven decontamination APIs */
void utility_antimatter_purge_env(void);
void utility_antimatter_purge_cfg(utility_tri_cfg_t *cfg);
void utility_antimatter_plunger_cfg(utility_tri_cfg_t *cfg, int verbose);
void utility_antimatter_purge_state(utility_antimatter_state_t *state);
void utility_antimatter_plunger_state(utility_antimatter_state_t *state, int verbose);

/* Backward-compatible entry points (scrub environment cleanly with zero extern globals) */
void utility_antimatter_plunger(int verbose);
void utility_antimatter_purge(void);

#ifdef __cplusplus
}
#endif

#ifndef utility_antimatter_plunger
#define utility_antimatter_plunger utility_antimatter_plunger
#define utility_antimatter_probe_environment utility_antimatter_probe_environment
#endif

#endif /* UTILITY_ANTIMATTER_H */
