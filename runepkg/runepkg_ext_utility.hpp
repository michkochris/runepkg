/******************************************************************************
- Filename:    runepkg_ext_utility.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Tier 2 C++ extended utility helpers backed by Layer 0 libarchutils.a
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_UTILITY_HPP
#define RUNEPKG_EXT_UTILITY_HPP

#include <string>
#include <vector>
#include <map>
#include <string_view>
#include <filesystem>
#include <cstdint>
#include <sys/types.h>

namespace runepkg::util {

std::string trim(const std::string& str);
std::string trim_left(const std::string& str);
std::string trim_right(const std::string& str);
std::vector<std::string> split(const std::string& str, char delimiter);
std::string join(const std::vector<std::string>& elements, const std::string& delimiter);
bool starts_with(std::string_view str, std::string_view prefix);
bool ends_with(std::string_view str, std::string_view suffix);
std::string to_lower(const std::string& str);
std::string to_upper(const std::string& str);
std::string format_bytes(uint64_t bytes);

std::string read_file_to_string(const std::filesystem::path& filepath);
bool write_string_to_file_atomic(const std::filesystem::path& filepath, const std::string& content);
std::vector<std::string> read_file_lines(const std::filesystem::path& filepath);
bool create_directories_secure(const std::filesystem::path& dir_path, mode_t mode = 0755);
bool remove_recursive(const std::filesystem::path& target);
bool copy_tree(const std::filesystem::path& src, const std::filesystem::path& dst);
bool extract_tar(const std::filesystem::path& tarball, const std::filesystem::path& dest_dir);

bool exec_command(const std::string& cmd, std::string& output_out, int& exit_code_out);
std::map<std::string, std::string> parse_deb_control_fields(const std::string& control_text);

std::vector<std::string> c_array_to_vector(const char** c_arr, int count);
char** vector_to_c_array(const std::vector<std::string>& vec, int* out_count);
void free_c_array(char** arr, int count);

void log_info(const std::string& msg);
void log_warn(const std::string& msg);
void log_error(const std::string& msg, const std::string& log_dir = "");

} // namespace runepkg::util

#endif /* RUNEPKG_EXT_UTILITY_HPP */
