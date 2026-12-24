/******************************************************************************
- Filename:    runepkg_ext_security.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Tier 2 security perimeter, path sanitizer, and trust verification
               backed by zero-dependency Layer 0 libarchutils.a SHA-256.
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_SECURITY_HPP
#define RUNEPKG_EXT_SECURITY_HPP

#include <string>
#include <vector>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <cstddef>
#include <sys/types.h>

namespace runepkg::security {

std::vector<std::string> find_system_keyring_paths();
bool verify_gpg_signature(const std::string& filepath, const std::string& keyring_path = "");
bool verify_sha256_checksum(const std::string& filepath, const std::string& expected_hex_hash);
bool verify_sha512_checksum(const std::string& filepath, const std::string& expected_hex_hash);

bool sanitize_extract_path(const std::string& target_base_dir,
                           const std::string& entry_path,
                           std::string& resolved_path_out);

bool apply_extraction_resource_limits(size_t max_uncompressed_bytes, size_t max_files);

class ExtractionQuotaTracker {
public:
    ExtractionQuotaTracker(uint64_t max_bytes, uint32_t max_file_count);
    bool add_bytes(uint64_t bytes);
    bool increment_file_count();
    uint64_t get_total_bytes() const { return current_bytes_; }
    uint32_t get_total_files() const { return current_files_; }

private:
    uint64_t max_bytes_;
    uint32_t max_files_;
    uint64_t current_bytes_ = 0;
    uint32_t current_files_ = 0;
};

bool drop_privileges(const std::string& username);
bool is_root();

class SandboxWorker {
public:
    static int execute(const std::function<int()>& worker_func, const std::string& username = "_apt");
};

bool validate_ffi_string(const char* str, size_t max_allowed_len);
void* secure_ffi_buffer_alloc(size_t size);
void secure_ffi_buffer_free(void* ptr, size_t size);

} // namespace runepkg::security

#endif /* RUNEPKG_EXT_SECURITY_HPP */
