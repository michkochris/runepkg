/******************************************************************************
- Filename:    runepkg_ext_multiarch.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Debian Multi-Arch configuration and GNU triplet resolution
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_MULTIARCH_HPP
#define RUNEPKG_EXT_MULTIARCH_HPP

#include <string>
#include <vector>

struct DebianMultiArchConfig {
    std::string deb_build_arch;
    std::string deb_build_triplet;
    std::string deb_host_arch;
    std::string deb_host_triplet;
    std::string lib_dir;
    std::string pkgconfig_dir;
    std::string sysroot;
    bool is_cross_compiling;
};

class DebianMultiArchEngine {
public:
    static std::string deb_arch_to_gnu_triplet(const std::string& deb_arch);
    static std::string gnu_triplet_to_deb_arch(const std::string& triplet);
    static std::string get_host_native_deb_arch();
    static DebianMultiArchConfig configure_multiarch(const std::string& target_arch);
    static int export_multiarch_env(const DebianMultiArchConfig& config);
    static void print_multiarch_info(const DebianMultiArchConfig& config);
};

#endif /* RUNEPKG_EXT_MULTIARCH_HPP */
