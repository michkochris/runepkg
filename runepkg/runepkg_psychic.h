#ifndef UTILITY_PSYCHIC_H
#define UTILITY_PSYCHIC_H

#include "utility_psychic.h"

#define UTILITY_ARCH_AMD64   UTILITY_ARCH_AMD64
#define UTILITY_ARCH_ARM64   UTILITY_ARCH_ARM64
#define UTILITY_ARCH_RISCV64 UTILITY_ARCH_RISCV64
#define UTILITY_ARCH_ARMHF   UTILITY_ARCH_ARMHF
#define UTILITY_ARCH_I386    UTILITY_ARCH_I386

#define UTILITY_MA_NONE      UTILITY_MA_NONE
#define UTILITY_MA_SAME      UTILITY_MA_SAME
#define UTILITY_MA_FOREIGN   UTILITY_MA_FOREIGN
#define UTILITY_MA_ALLOWED   UTILITY_MA_ALLOWED
#define UTILITY_MA_NO        UTILITY_MA_NO

typedef utility_multiarch_mode_t RunePkgMultiArchMode;
typedef utility_target_spec_t RunePkgTargetSpec;

#define utility_psychic_normalize_deb_arch utility_psychic_normalize_deb_arch
#define utility_psychic_parse_target_arch utility_psychic_parse_target_arch
#define utility_psychic_resolve_dependency_arch utility_psychic_resolve_dependency_arch
#define utility_psychic_is_multiarch_satisfied utility_psychic_is_multiarch_satisfied
#define utility_psychic_check_fhs_symlinks utility_psychic_check_fhs_symlinks
#define utility_psychic_reconcile_ld_symlink utility_psychic_reconcile_ld_symlink
#define utility_psychic_prophecy_check utility_psychic_prophecy_check
#define utility_psychic_free_target_spec utility_psychic_free_target_spec
#define utility_psychic_parse_multiarch_mode utility_psychic_parse_multiarch_mode

#endif /* UTILITY_PSYCHIC_H */
