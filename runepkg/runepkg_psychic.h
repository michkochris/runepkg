#ifndef RUNEPKG_PSYCHIC_H
#define RUNEPKG_PSYCHIC_H

#include "utility_psychic.h"

#define RUNEPKG_ARCH_AMD64   UTILITY_ARCH_AMD64
#define RUNEPKG_ARCH_ARM64   UTILITY_ARCH_ARM64
#define RUNEPKG_ARCH_RISCV64 UTILITY_ARCH_RISCV64
#define RUNEPKG_ARCH_ARMHF   UTILITY_ARCH_ARMHF
#define RUNEPKG_ARCH_I386    UTILITY_ARCH_I386

#define RUNEPKG_MA_NONE      UTILITY_MA_NONE
#define RUNEPKG_MA_SAME      UTILITY_MA_SAME
#define RUNEPKG_MA_FOREIGN   UTILITY_MA_FOREIGN
#define RUNEPKG_MA_ALLOWED   UTILITY_MA_ALLOWED
#define RUNEPKG_MA_NO        UTILITY_MA_NO

typedef utility_multiarch_mode_t RunePkgMultiArchMode;
typedef utility_target_spec_t RunePkgTargetSpec;

#define runepkg_psychic_normalize_deb_arch utility_psychic_normalize_deb_arch
#define runepkg_psychic_parse_target_arch utility_psychic_parse_target_arch
#define runepkg_psychic_resolve_dependency_arch utility_psychic_resolve_dependency_arch
#define runepkg_psychic_is_multiarch_satisfied utility_psychic_is_multiarch_satisfied
#define runepkg_psychic_check_fhs_symlinks utility_psychic_check_fhs_symlinks
#define runepkg_psychic_reconcile_ld_symlink utility_psychic_reconcile_ld_symlink
#define runepkg_psychic_prophecy_check utility_psychic_prophecy_check
#define runepkg_psychic_free_target_spec utility_psychic_free_target_spec
#define runepkg_psychic_parse_multiarch_mode utility_psychic_parse_multiarch_mode

#endif /* RUNEPKG_PSYCHIC_H */
