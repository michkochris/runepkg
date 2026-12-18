#ifndef UTILITY_ANTIMATTER_H
#define UTILITY_ANTIMATTER_H

#include <stddef.h>
#include "utility_matter.h"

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

extern utility_decon_ctx_t g_env_info;

utility_decon_status_t utility_antimatter_probe_environment(const char *root, utility_decon_ctx_t *out_info);

utility_decon_status_t utility_antimatter_validate_deb_meta(
    utility_exec_mode_t mode,
    const char         *expected_arch,
    const char         *pkg_arch
);

utility_decon_status_t utility_antimatter_validate_payload(
    utility_exec_mode_t mode,
    const unsigned char *header_buf,
    unsigned long       buf_len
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

void utility_antimatter_plunger(int verbose);
void utility_antimatter_purge(void);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_ANTIMATTER_H */

#ifndef utility_antimatter_plunger
#define utility_antimatter_plunger utility_antimatter_plunger
#define utility_antimatter_probe_environment utility_antimatter_probe_environment
#endif
