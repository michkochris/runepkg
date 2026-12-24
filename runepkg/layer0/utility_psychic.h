/******************************************************************************
- Filename:    utility_psychic.h
- Author:      <michkochris@gmail.com>
- Date:        2026-09-04
- Description: Psychic multi-arch prophecy, usrmerge alignment, and dynamic linker symlink anchoring
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef UTILITY_PSYCHIC_H
#define UTILITY_PSYCHIC_H

#include "utility_portable.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Target Arch Constants */
#define UTILITY_ARCH_AMD64   "amd64"
#define UTILITY_ARCH_ARM64   "arm64"
#define UTILITY_ARCH_RISCV64 "riscv64"
#define UTILITY_ARCH_ARMHF   "armhf"
#define UTILITY_ARCH_I386    "i386"

typedef enum {
    UTILITY_MA_NONE = 0,
    UTILITY_MA_SAME,
    UTILITY_MA_FOREIGN,
    UTILITY_MA_ALLOWED,
    UTILITY_MA_NO
} utility_multiarch_mode_t;

typedef struct {
    char *deb_arch;
    char *gnu_triplet;
    char *gcc_bin;
    char *sysroot_path;
} utility_target_spec_t;

const char *utility_psychic_normalize_deb_arch(const char *arch);
int utility_psychic_parse_target_arch(const char *raw_target_arch, utility_target_spec_t *out_spec);
const char *utility_psychic_resolve_dependency_arch(const char *target_arch,
                                                    const char *host_arch,
                                                    const char *qualifier,
                                                    utility_multiarch_mode_t pkg_ma_mode);
int utility_psychic_is_multiarch_satisfied(const char *candidate_arch,
                                            utility_multiarch_mode_t candidate_ma_mode,
                                            const char *qualifier,
                                            const char *target_arch,
                                            const char *host_arch);
int utility_psychic_check_fhs_symlinks(const char *sysroot);
int utility_psychic_reconcile_ld_symlink(const char *sysroot);
int utility_psychic_prophecy_check(const char *sysroot_path, const char *target_arch);
void utility_psychic_free_target_spec(utility_target_spec_t *spec);
utility_multiarch_mode_t utility_psychic_parse_multiarch_mode(const char *ma_field);
int utility_psychic_inject_matryoshka_essentials(const char **pkg_names_in, int count_in, char ***pkg_names_out, int *count_out);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_PSYCHIC_H */
