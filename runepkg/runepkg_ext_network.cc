/******************************************************************************
- Filename:    runepkg_ext_network.cc
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: Tier 2 parallel network repository fetcher, mirror synchronization
               engine, and HTTP download manager — 100% ZERO external libraries
               (delegates HTTP/1.1 transport to Layer 0 libarchutils.a
               utility_net, decompression to utility_fluxmatter, and SHA-256 to
               utility_digestion).
- LICENSE:     GPLv3
 ******************************************************************************/

#include "runepkg_ext_compat.hpp"
#include "runepkg_ext_security.hpp"
#include "runepkg_ext_utility.hpp"
#include "runepkg_ext_guard.hpp"
#include "runepkg_ext_building.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <future>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <iomanip>
#include <chrono>
#include <mutex>
#include <atomic>
#include <queue>
#include <condition_variable>
#include <functional>
#include <type_traits>
#include <filesystem>

namespace fs = std::filesystem;

static const char* get_effective_arch() {
    static std::string cached_target_arch;
    if (g_target_arch && g_target_arch[0] != '\0') {
        RunePkgTargetSpec spec;
        memset(&spec, 0, sizeof(spec));
        if (runepkg_psychic_parse_target_arch(g_target_arch, &spec) == 0 && spec.deb_arch) {
            cached_target_arch = runepkg_psychic_normalize_deb_arch(spec.deb_arch);
            runepkg_psychic_free_target_spec(&spec);
            return cached_target_arch.c_str();
        }
        return runepkg_psychic_normalize_deb_arch(g_target_arch);
    }
    if (g_active_profile && g_active_profile->deb_host_arch && g_active_profile->deb_host_arch[0]) {
        return runepkg_psychic_normalize_deb_arch(g_active_profile->deb_host_arch);
    }
    const char* arch = runepkg_host_get_architecture();
    if (arch && std::strcmp(arch, "unknown") != 0) return runepkg_psychic_normalize_deb_arch(arch);
    return "amd64";
}
#define G_ARCH get_effective_arch()

class ParallelExecutor {
public:
    explicit ParallelExecutor(size_t max_threads = 0) : stop(false) {
        if (max_threads == 0) {
            max_threads = std::thread::hardware_concurrency();
            if (max_threads == 0) max_threads = 8;
        }
        for (size_t i = 0; i < max_threads; ++i)
            workers.emplace_back([this] {
                for (;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(this->queue_mutex);
                        this->condition.wait(lock, [this] { return this->stop || !this->tasks.empty(); });
                        if (this->stop && this->tasks.empty()) return;
                        task = std::move(this->tasks.front());
                        this->tasks.pop();
                    }
                    task();
                }
            });
    }

    template<class F, class... Args>
    auto enqueue(F&& f, Args&&... args) -> std::future<std::invoke_result_t<F, Args...>> {
        using return_type = std::invoke_result_t<F, Args...>;
        auto task = std::make_shared<std::packaged_task<return_type()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...));
        std::future<return_type> res = task->get_future();
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            if (stop) throw std::runtime_error("enqueue on stopped ParallelExecutor");
            tasks.emplace([task] { (*task)(); });
        }
        condition.notify_one();
        return res;
    }

    ~ParallelExecutor() {
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            stop = true;
        }
        condition.notify_all();
        for (std::thread &worker : workers) worker.join();
    }

private:
    std::vector<std::thread> workers;
    std::queue<std::function<void()>> tasks;
    std::mutex queue_mutex;
    std::condition_variable condition;
    bool stop;
};

static std::atomic<int> g_finished_count{0};
static std::mutex g_progress_mutex;
static std::map<std::string, double> g_active_downloads;
static std::unordered_set<std::string> g_completed_names;
static int g_total_to_download = 0;

static const char* ELDER_FUTHARK[] = {
    "ᚠ", "ᚢ", "ᚦ", "ᚨ", "ᚱ", "ᚲ", "ᚷ", "ᚹ",
    "ᚺ", "ᚾ", "ᛁ", "ᛃ", "ᛇ", "ᛈ", "ᛉ", "ᛊ",
    "ᛏ", "ᛒ", "ᛖ", "ᛗ", "ᛚ", "ᛜ", "ᛞ", "ᛟ"
};

static void render_runic_bar(int width, double fraction) {
    int pos = static_cast<int>(width * fraction);
    std::cout << "[";
    for (int i = 0; i < width; ++i) {
        if (i < pos) std::cout << ELDER_FUTHARK[i % 24];
        else std::cout << "·";
    }
    std::cout << "]";
}

static void print_multi_progress() {
    if (g_active_downloads.empty()) {
        if (g_finished_count >= g_total_to_download && g_total_to_download > 0) {
        }
    }
}

static void update_progress(const std::string& name, double fraction) {
    if (fraction >= 1.0) {
        std::string display_name = name;
        if (display_name.length() > 25) display_name = display_name.substr(0, 22) + "...";

        {
            std::lock_guard<std::mutex> lock(g_progress_mutex);
            if (g_completed_names.find(name) == g_completed_names.end()) {
                g_completed_names.insert(name);
                g_active_downloads.erase(name);

                g_finished_count++;
                std::cout << "\r\033[K  \033[1;34m->\033[0m " << std::left << std::setw(25) << display_name << " ";
                render_runic_bar(20, 1.0);
                std::cout << " 100.0%" << std::endl;
            }
        }
    } else {
        static std::map<std::string, int> last_percent;
        int current_percent = static_cast<int>(fraction * 100);

        std::lock_guard<std::mutex> lock(g_progress_mutex);
        if (last_percent[name] != current_percent) {
            std::string display_name = name;
            if (display_name.length() > 25) display_name = display_name.substr(0, 22) + "...";

            g_active_downloads[name] = fraction;
            last_percent[name] = current_percent;

            std::cout << "\r\033[K  \033[1;34m->\033[0m " << std::left << std::setw(25) << display_name << " ";
            render_runic_bar(20, fraction);
            std::cout << " " << std::fixed << std::setprecision(1) << std::right << std::setw(5) << (fraction * 100.0) << "%" << std::flush;
        }
    }
    print_multi_progress();
}

struct DownloadTask {
    std::string url;
    std::string dest_path;
    std::string pkg_name;
    size_t size = 0;
    bool success = false;
};

struct Layer0SinkCtx {
    FILE *fp;
    uint64_t bytes_written;
};

static long layer0_file_body_sink(const void *chunk, size_t len, void *ctx) {
    Layer0SinkCtx *s = static_cast<Layer0SinkCtx*>(ctx);
    if (!s || !s->fp) return static_cast<long>(UTILITY_ERROR);
    if (chunk == NULL && len == 0) {
        fflush(s->fp);
        return 0;
    }
    if (len == 0) return 0;
    if (fwrite(chunk, 1, len, s->fp) != len) return static_cast<long>(UTILITY_ERROR);
    s->bytes_written += static_cast<uint64_t>(len);
    return static_cast<long>(len);
}

struct Layer0ProgressCtx {
    std::string pkg_name;
    uint64_t initial_offset;
    uint64_t expected_size;
};

static void layer0_progress_cb(uint64_t done, uint64_t total, void *ctx) {
    Layer0ProgressCtx *p = static_cast<Layer0ProgressCtx*>(ctx);
    if (!p) return;
    uint64_t eff_total = total;
    if (eff_total == 0 && p->expected_size > p->initial_offset) {
        eff_total = p->expected_size - p->initial_offset;
    }
    uint64_t full_total = p->initial_offset + eff_total;
    uint64_t full_now = p->initial_offset + done;
    if (full_total > 0) {
        double frac = static_cast<double>(full_now) / static_cast<double>(full_total);
        if (frac > 0.999) frac = 0.999;
        update_progress(p->pkg_name, frac);
    }
}

static bool download_file(const std::string& url,
                          const std::string& dest_path,
                          size_t expected_size = 0,
                          std::string pkg_name = "",
                          bool force_refresh = false,
                          std::string expected_sha256 = "") {
    if (pkg_name.empty()) {
        size_t slash = url.find_last_of('/');
        pkg_name = (slash != std::string::npos) ? url.substr(slash + 1) : url;
    }

    if (!force_refresh && runepkg_util_file_exists(dest_path.c_str())) {
        if (!expected_sha256.empty()) {
            if (!runepkg::security::verify_sha256_checksum(dest_path, expected_sha256)) {
                unlink(dest_path.c_str());
            } else {
                {
                    std::lock_guard<std::mutex> lock(g_progress_mutex);
                    if (g_completed_names.find(pkg_name) == g_completed_names.end()) {
                        g_completed_names.insert(pkg_name);
                        g_finished_count++;
                        print_multi_progress();
                    }
                }
                return true;
            }
        } else {
            struct stat st;
            if (stat(dest_path.c_str(), &st) == 0 && st.st_size > 0 &&
                (expected_size == 0 || static_cast<size_t>(st.st_size) == expected_size)) {
                {
                    std::lock_guard<std::mutex> lock(g_progress_mutex);
                    if (g_completed_names.find(pkg_name) == g_completed_names.end()) {
                        g_completed_names.insert(pkg_name);
                        g_finished_count++;
                        print_multi_progress();
                    }
                }
                return true;
            }
        }
    }

    update_progress(pkg_name, 0.0);

    utility_tri_cfg_t cfg;
    utility_tri_cfg_init(&cfg);
    cfg.connect_timeout_ms = 15000;
    cfg.io_timeout_ms = 30000;

    const int MAX_RETRIES = 5;
    for (int attempt = 1; attempt <= MAX_RETRIES; ++attempt) {
        uint64_t existing_size = 0;
        struct stat st;
        if (!force_refresh && stat(dest_path.c_str(), &st) == 0 && st.st_size > 0) {
            if (expected_size > 0 && static_cast<size_t>(st.st_size) == expected_size) {
                update_progress(pkg_name, 1.0);
                return true;
            }
            if (expected_size == 0 || static_cast<size_t>(st.st_size) < expected_size) {
                existing_size = static_cast<uint64_t>(st.st_size);
            } else {
                unlink(dest_path.c_str());
            }
        } else if (force_refresh) {
            unlink(dest_path.c_str());
        }

        FILE *fp = fopen(dest_path.c_str(), existing_size > 0 ? "ab" : "wb");
        if (!fp) return false;

        utility_net_session_t *session = utility_net_session_create(&cfg, UTILITY_PROTO_HTTP1_1);
        if (!session) {
            fclose(fp);
            return false;
        }

        Layer0SinkCtx sink_ctx{fp, 0};
        Layer0ProgressCtx prog_ctx{pkg_name, existing_size, static_cast<uint64_t>(expected_size)};

        utility_net_req_t req;
        memset(&req, 0, sizeof(req));
        req.method = "GET";
        req.url = url.c_str();
        req.range_start = existing_size;
        req.max_redirects = 10;
        req.connect_timeout_ms = 15000;
        req.io_timeout_ms = 30000;
        req.body_sink = layer0_file_body_sink;
        req.body_sink_ctx = &sink_ctx;
        req.progress_cb = layer0_progress_cb;
        req.progress_ctx = &prog_ctx;

        utility_net_resp_t resp;
        memset(&resp, 0, sizeof(resp));

        utility_error_t rc = utility_net_execute(session, &req, &resp);
        utility_net_session_destroy(session);

        bool http_ok = (rc == UTILITY_SUCCESS &&
                        ((existing_size == 0 && resp.status_code == 200) ||
                         (existing_size > 0 && resp.status_code == 206)));

        if (http_ok) {
            fflush(fp);
            fsync(fileno(fp));
        }
        fclose(fp);

        if (http_ok) {
            if (expected_size > 0) {
                if (stat(dest_path.c_str(), &st) == 0 && static_cast<size_t>(st.st_size) != expected_size) {
                    unlink(dest_path.c_str());
                    if (attempt < MAX_RETRIES) {
                        usleep(1000000 * attempt);
                        continue;
                    }
                    return false;
                }
            }
            if (!expected_sha256.empty()) {
                if (!runepkg::security::verify_sha256_checksum(dest_path, expected_sha256)) {
                    unlink(dest_path.c_str());
                    if (attempt < MAX_RETRIES) {
                        usleep(1000000 * attempt);
                        continue;
                    }
                    return false;
                }
            }
            update_progress(pkg_name, 1.0);
            return true;
        }

        /* Fast-fail on permanent HTTP 404 (e.g. missing .gz fallback to .xz) */
        if (resp.status_code == 404) {
            unlink(dest_path.c_str());
            return false;
        }

        /* If server ignored Range: and sent 200, or returned 4xx, reset file and retry cleanly */
        if (existing_size > 0 && resp.status_code == 200) {
            unlink(dest_path.c_str());
        } else if (resp.status_code >= 400 || resp.status_code == 416) {
            unlink(dest_path.c_str());
        }

        if (attempt < MAX_RETRIES) {
            usleep(1000000 * attempt);
            continue;
        }
    }

    unlink(dest_path.c_str());
    return false;
}

static bool decompress_stream_layer0(const std::string& src, const std::string& dest, runepkg_format_t fmt) {
    int in_fd = open(src.c_str(), O_RDONLY);
    int out_fd = open(dest.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (in_fd < 0 || out_fd < 0) {
        if (in_fd >= 0) close(in_fd);
        if (out_fd >= 0) close(out_fd);
        return false;
    }

    runepkg_stream_t in_s, out_s;
    runepkg_raw_fd_ctx_t in_ctx, out_ctx;
    runepkg_rawmatter_init_fd_stream(&in_s, &in_ctx, in_fd, 1, 0);
    runepkg_rawmatter_init_fd_stream(&out_s, &out_ctx, out_fd, 0, 0);

    runepkg_matter_status_t st = runepkg_fluxmatter_decompress_stream(&in_s, &out_s, fmt, 0);
    runepkg_rawmatter_close(&in_s);
    runepkg_rawmatter_close(&out_s);

    if (st == RUNEPKG_MATTER_OK) {
        fsync(out_fd);
        close(out_fd);
        return true;
    }
    close(out_fd);
    unlink(dest.c_str());
    return false;
}

static bool decompress_file(const std::string& src, const std::string& dest) {
    if (src.size() > 3 && src.substr(src.size() - 3) == ".gz") {
        return decompress_stream_layer0(src, dest, RUNEPKG_FMT_GZIP);
    } else if (src.size() > 3 && src.substr(src.size() - 3) == ".xz") {
        return decompress_stream_layer0(src, dest, RUNEPKG_FMT_XZ);
    } else if (src.size() > 4 && src.substr(src.size() - 4) == ".zst") {
        return decompress_stream_layer0(src, dest, RUNEPKG_FMT_ZSTD);
    } else {
        std::ifstream src_f(src, std::ios::binary);
        std::ofstream dst_f(dest, std::ios::binary);
        if (src_f.is_open() && dst_f.is_open()) {
            dst_f << src_f.rdbuf();
            return true;
        }
        return false;
    }
}

static bool download_package_index_task(DownloadTask* task, const std::string& display_name) {
    if (download_file(task->url, task->dest_path, task->size, display_name, true)) {
        return true;
    }
    if (task->url.size() > 3 && task->url.substr(task->url.size() - 3) == ".gz") {
        std::string alt_url = task->url.substr(0, task->url.size() - 3) + ".xz";
        std::string alt_dest = task->dest_path.substr(0, task->dest_path.size() - 3) + ".xz";
        if (download_file(alt_url, alt_dest, task->size, display_name, true)) {
            task->url = alt_url;
            task->dest_path = alt_dest;
            return true;
        }
        std::string raw_url = task->url.substr(0, task->url.size() - 3);
        std::string raw_dest = task->dest_path.substr(0, task->dest_path.size() - 3);
        if (download_file(raw_url, raw_dest, task->size, display_name, true)) {
            task->url = raw_url;
            task->dest_path = raw_dest;
            return true;
        }
    } else if (task->url.size() > 3 && task->url.substr(task->url.size() - 3) == ".xz") {
        std::string alt_url = task->url.substr(0, task->url.size() - 3) + ".gz";
        std::string alt_dest = task->dest_path.substr(0, task->dest_path.size() - 3) + ".gz";
        if (download_file(alt_url, alt_dest, task->size, display_name, true)) {
            task->url = alt_url;
            task->dest_path = alt_dest;
            return true;
        }
    }
    return false;
}

struct IndexEntry {
    char name[64];
    uint32_t file_id;
    uint32_t offset;

    bool operator<(const IndexEntry& other) const {
        return std::strcmp(name, other.name) < 0;
    }
};

struct PkgMetadata {
    std::string name;
    std::string version;
    std::string url;
    std::string depends;
    std::string pre_depends;
    std::string provides;
    std::string build_depends;
    std::string build_depends_indep;
    std::string build_depends_arch;
    std::string conflicts;
    std::string breaks;
    std::string recommends;
    std::string suggests;
    std::string installed_size;
    std::string filename;
    std::string source_name;
    std::string description;
    std::string maintainer;
    std::string section;
    std::string priority;
    std::string homepage;
    std::string architecture;
    size_t size = 0;
};

struct RepoIndex {
    std::vector<IndexEntry> entries;
    std::vector<std::string> file_list;
    bool loaded = false;
};

static RepoIndex g_pkg_index;
static RepoIndex g_src_index;

struct RepoMapping {
    std::unordered_map<std::string, std::string> mapping;
    bool loaded = false;
};
static RepoMapping g_repo_mapping;

static std::unordered_map<std::string, PkgMetadata> g_metadata_cache;
static std::mutex g_metadata_cache_mutex;

static std::string effective_db_dir_str() {
    const char *eff = runepkg_config_get_effective_db_dir();
    if (eff && eff[0] != '\0') return std::string(eff);
    if (g_runepkg_db_dir && g_runepkg_db_dir[0] != '\0') return std::string(g_runepkg_db_dir);
    return "/srv/lib/runepkg_dir/runepkg_db";
}

static void ensure_index_loaded(bool is_source) {
    RepoIndex &idx_cache = is_source ? g_src_index : g_pkg_index;
    if (idx_cache.loaded) return;

    std::string index_name = is_source ? "repo_src_index.bin" : "repo_index.bin";
    std::string file_list_name = is_source ? "repo_src_files.txt" : "repo_files.txt";
    std::string index_path = effective_db_dir_str() + "/" + index_name;
    std::string file_list_path = effective_db_dir_str() + "/" + file_list_name;

    std::ifstream idx(index_path, std::ios::binary);
    if (idx.is_open()) {
        uint32_t count = 0;
        if (idx.read(reinterpret_cast<char*>(&count), sizeof(count))) {
            idx_cache.entries.resize(count);
            idx.read(reinterpret_cast<char*>(idx_cache.entries.data()),
                     static_cast<std::streamsize>(count * sizeof(IndexEntry)));
        }
        idx.close();
    }

    std::ifstream flist(file_list_path);
    if (flist.is_open()) {
        std::string line;
        while (std::getline(flist, line)) {
            if (!line.empty()) {
                if (line.back() == '\r') line.pop_back();
                idx_cache.file_list.push_back(line);
            }
        }
        flist.close();
    }
    idx_cache.loaded = true;
}

static inline void ensure_repo_mapping_loaded() {
    if (g_repo_mapping.loaded) return;
    std::string mapping_path = effective_db_dir_str() + "/repo_url_mapping.txt";
    std::ifstream mapping(mapping_path);
    if (mapping.is_open()) {
        std::string m_type, m_url, m_file;
        while (mapping >> m_type >> m_url >> m_file) {
            g_repo_mapping.mapping[m_file] = m_url;
        }
        mapping.close();
    }
    g_repo_mapping.loaded = true;
}

static std::string normalize_url(const std::string& url) {
    std::string safe_url = url;
    for (char &c : safe_url) {
        if (c == '/' || c == ':') c = '_';
    }
    return safe_url;
}

struct SourceFile {
    std::string filename;
    size_t size;
};

struct SourceMetadata {
    std::string name;
    std::string base_url;
    std::string build_depends;
    std::vector<SourceFile> files;
};

extern "C" int runepkg_cpp_ffi_available(void) {
    return 1;
}

static std::unordered_map<std::string, std::string> get_latest_versions() {
    std::unordered_map<std::string, std::string> latest_versions;
    std::string file_list_path = effective_db_dir_str() + "/repo_files.txt";
    std::ifstream flist(file_list_path);
    if (!flist.is_open()) return latest_versions;

    std::vector<std::string> pkg_files;
    std::string line;
    while (std::getline(flist, line)) {
        if (!line.empty()) {
            if (line.back() == '\r') line.pop_back();
            pkg_files.push_back(line);
        }
    }
    flist.close();

    for (const auto& filename : pkg_files) {
        std::ifstream infile(filename, std::ios::binary);
        if (!infile.is_open()) continue;
        std::string pkg_name, pkg_version;
        while (std::getline(infile, line)) {
            if (line.empty() || line == "\r") {
                if (!pkg_name.empty()) {
                    if (latest_versions.find(pkg_name) == latest_versions.end() ||
                        runepkg_util_compare_versions(pkg_version.c_str(), latest_versions[pkg_name].c_str()) > 0) {
                        latest_versions[pkg_name] = pkg_version;
                    }
                    pkg_name.clear();
                    pkg_version.clear();
                }
                continue;
            }
            if (line.compare(0, 9, "Package: ") == 0) {
                pkg_name = line.substr(9);
                if (!pkg_name.empty() && pkg_name.back() == '\r') pkg_name.pop_back();
            } else if (line.compare(0, 9, "Version: ") == 0) {
                pkg_version = line.substr(9);
                if (!pkg_version.empty() && pkg_version.back() == '\r') pkg_version.pop_back();
            }
        }
        if (!pkg_name.empty()) {
            if (latest_versions.find(pkg_name) == latest_versions.end() ||
                runepkg_util_compare_versions(pkg_version.c_str(), latest_versions[pkg_name].c_str()) > 0) {
                latest_versions[pkg_name] = pkg_version;
            }
        }
    }
    return latest_versions;
}

static void build_index(const std::vector<std::string>& pkg_files, const std::string& index_bin_path, const std::string& file_list_path) {
    std::vector<IndexEntry> index;
    std::vector<std::string> file_list;
    for (size_t f_idx = 0; f_idx < pkg_files.size(); f_idx++) {
        std::ifstream infile(pkg_files[f_idx], std::ios::binary);
        if (!infile.is_open()) continue;
        file_list.push_back(pkg_files[f_idx]);
        uint32_t current_file_id = static_cast<uint32_t>(file_list.size() - 1);
        std::string line;
        uint32_t current_offset = 0, stanza_offset = 0;
        std::string pkg_name, provides_list;
        while (std::getline(infile, line)) {
            uint32_t len = static_cast<uint32_t>(line.length() + 1);
            if (line.empty() || line == "\r") {
                if (!pkg_name.empty()) {
                    IndexEntry entry;
                    memset(&entry, 0, sizeof(entry));
                    std::strncpy(entry.name, pkg_name.c_str(), 63);
                    entry.file_id = current_file_id;
                    entry.offset = stanza_offset;
                    index.push_back(entry);
                    if (!provides_list.empty()) {
                        std::stringstream ss(provides_list);
                        std::string virt_pkg;
                        while (std::getline(ss, virt_pkg, ',')) {
                            size_t first = virt_pkg.find_first_not_of(" \t");
                            if (first == std::string::npos) continue;
                            virt_pkg.erase(0, first);
                            virt_pkg.erase(virt_pkg.find_last_not_of(" \t") + 1);
                            size_t ver_start = virt_pkg.find_first_of(" (");
                            if (ver_start != std::string::npos) virt_pkg = virt_pkg.substr(0, ver_start);
                            if (!virt_pkg.empty()) {
                                IndexEntry v_entry;
                                memset(&v_entry, 0, sizeof(v_entry));
                                std::strncpy(v_entry.name, virt_pkg.c_str(), 63);
                                v_entry.file_id = current_file_id;
                                v_entry.offset = stanza_offset;
                                index.push_back(v_entry);
                            }
                        }
                    }
                    pkg_name.clear();
                    provides_list.clear();
                }
                stanza_offset = current_offset + len;
            } else if (line.compare(0, 9, "Package: ") == 0) {
                pkg_name = line.substr(9);
                if (!pkg_name.empty() && pkg_name.back() == '\r') pkg_name.pop_back();
            } else if (line.compare(0, 10, "Provides: ") == 0) {
                provides_list = line.substr(10);
                if (!provides_list.empty() && provides_list.back() == '\r') provides_list.pop_back();
            }
            current_offset += len;
        }
        if (!pkg_name.empty()) {
            IndexEntry entry;
            memset(&entry, 0, sizeof(entry));
            std::strncpy(entry.name, pkg_name.c_str(), 63);
            entry.file_id = current_file_id;
            entry.offset = stanza_offset;
            index.push_back(entry);
        }
    }
    std::sort(index.begin(), index.end());
    std::ofstream out_index(index_bin_path, std::ios::binary);
    if (out_index.is_open()) {
        uint32_t count = static_cast<uint32_t>(index.size());
        out_index.write(reinterpret_cast<const char*>(&count), sizeof(count));
        out_index.write(reinterpret_cast<const char*>(index.data()),
                        static_cast<std::streamsize>(index.size() * sizeof(IndexEntry)));
        out_index.close();
        int fd = open(index_bin_path.c_str(), O_WRONLY);
        if (fd != -1) { fsync(fd); close(fd); }
    }
    std::ofstream out_files(file_list_path);
    if (out_files.is_open()) {
        for (const auto& f : file_list) out_files << f << "\n";
        out_files.close();
        int fd = open(file_list_path.c_str(), O_WRONLY);
        if (fd != -1) { fsync(fd); close(fd); }
    }
}

extern "C" int runepkg_ext_update(void) {
    TransactionContext tx_ctx;
    runepkg::RunepkgTransactionGuard guard(&tx_ctx, "update", "1.0");
    try {
        std::cout << "\033[1;32m[runepkg]\033[0m Starting parallel repository update..." << std::endl;
        runepkg::util::log_info("Starting parallel repository update");
        auto start_time = std::chrono::high_resolution_clock::now();
        if (!g_sources || g_sources_count == 0) {
            std::cerr << "Error: No sources configured in runepkgconfig." << std::endl;
            return -1;
        }

        g_pkg_index.loaded = false;
        g_src_index.loaded = false;
        g_repo_mapping.loaded = false;
        g_pkg_index.entries.clear();
        g_pkg_index.file_list.clear();
        g_src_index.entries.clear();
        g_src_index.file_list.clear();
        g_repo_mapping.mapping.clear();
        {
            std::lock_guard<std::mutex> lock(g_metadata_cache_mutex);
            g_metadata_cache.clear();
        }

        const char *eff_db_path = runepkg_config_get_effective_db_dir();
        std::string effective_lists_dir = eff_db_path ? std::string(eff_db_path) + "/lists" :
                                          (g_runepkg_lists_dir ? g_runepkg_lists_dir : "/srv/lib/runepkg_dir/runepkg_db/lists");
        runepkg_util_create_dir_recursive(effective_lists_dir.c_str(), 0755);

        std::vector<DownloadTask> bin_tasks, src_tasks;
        std::vector<std::string> bin_pkg_files, src_pkg_files;
        for (int i = 0; i < g_sources_count; i++) {
            std::string base_url = g_sources[i]->url;
            if (!base_url.empty() && base_url.back() != '/') base_url += '/';
            std::string suite = g_sources[i]->suite;
            std::stringstream ss(g_sources[i]->components);
            std::string component;
            while (ss >> component) {
                std::string url, dest_path;
                if (std::string(g_sources[i]->type) == "deb") {
                    url = base_url + "dists/" + suite + "/" + component + "/binary-" + G_ARCH + "/Packages.gz";
                    dest_path = effective_lists_dir + "/" + normalize_url(url);
                    bin_tasks.push_back({url, dest_path, "", 0, false});
                } else if (std::string(g_sources[i]->type) == "deb-src") {
                    url = base_url + "dists/" + suite + "/" + component + "/source/Sources.gz";
                    dest_path = effective_lists_dir + "/" + normalize_url(url);
                    src_tasks.push_back({url, dest_path, "", 0, false});
                }
            }
        }
        std::cout << "Downloading " << bin_tasks.size() + src_tasks.size() << " package lists..." << std::endl;

        {
            std::lock_guard<std::mutex> lock(g_progress_mutex);
            g_finished_count = 0;
            g_completed_names.clear();
            g_active_downloads.clear();
            g_total_to_download = g_sources_count;
        }
        for (int i = 0; i < g_sources_count; i++) {
            std::string base_url = g_sources[i]->url;
            if (!base_url.empty() && base_url.back() != '/') base_url += '/';
            std::string release_url = base_url + "dists/" + g_sources[i]->suite + "/InRelease";
            std::string release_path = effective_lists_dir + "/" + normalize_url(release_url);
            if (download_file(release_url, release_path, 0, "InRelease (" + std::string(g_sources[i]->suite) + ")", true)) {
                if (runepkg::security::verify_gpg_signature(release_path)) {
                    std::cout << "  \033[1;32m[gpg]\033[0m Verified OpenPGP signature for " << g_sources[i]->suite << std::endl;
                }
            }
        }

        std::vector<std::future<bool>> futures;
        std::vector<DownloadTask*> all_tasks_ptrs;
        for (auto& t : bin_tasks) all_tasks_ptrs.push_back(&t);
        for (auto& t : src_tasks) all_tasks_ptrs.push_back(&t);
        {
            std::lock_guard<std::mutex> lock(g_progress_mutex);
            g_finished_count = 0;
            g_completed_names.clear();
            g_active_downloads.clear();
            g_total_to_download = static_cast<int>(all_tasks_ptrs.size());
        }
        for (auto* task : all_tasks_ptrs) {
            if (runepkg_util_file_exists(task->dest_path.c_str())) unlink(task->dest_path.c_str());
        }

        ParallelExecutor pool(8);
        for (auto* task : all_tasks_ptrs) {
            std::string display_name;
            size_t dists_pos = task->url.find("/dists/");
            if (dists_pos != std::string::npos) {
                display_name = task->url.substr(dists_pos + 7);
                size_t last_slash = display_name.find_last_of('/');
                if (last_slash != std::string::npos) display_name = display_name.substr(0, last_slash);
            } else {
                display_name = task->url;
            }

            futures.push_back(pool.enqueue([task, display_name]() {
                return download_package_index_task(task, display_name);
            }));
        }
        for (size_t i = 0; i < all_tasks_ptrs.size(); i++) {
            all_tasks_ptrs[i]->success = futures[i].get();
            if (all_tasks_ptrs[i]->success) {
                std::string decompressed = all_tasks_ptrs[i]->dest_path;
                if (decompressed.size() > 3 && (decompressed.substr(decompressed.size() - 3) == ".gz" ||
                                                decompressed.substr(decompressed.size() - 3) == ".xz")) {
                    decompressed = decompressed.substr(0, decompressed.size() - 3);
                } else if (decompressed.size() > 4 && decompressed.substr(decompressed.size() - 4) == ".zst") {
                    decompressed = decompressed.substr(0, decompressed.size() - 4);
                } else {
                    decompressed += ".unpacked";
                }
                if (decompress_file(all_tasks_ptrs[i]->dest_path, decompressed)) {
                    bool is_bin = false;
                    for (auto& t : bin_tasks) if (&t == all_tasks_ptrs[i]) is_bin = true;
                    if (is_bin) bin_pkg_files.push_back(decompressed);
                    else src_pkg_files.push_back(decompressed);
                }
            }
        }

        std::cout << std::endl << "Building Hybrid Binary and Source Indexes..." << std::endl;
        std::string db_dir_str = effective_db_dir_str();
        build_index(bin_pkg_files, db_dir_str + "/repo_index.bin", db_dir_str + "/repo_files.txt");
        build_index(src_pkg_files, db_dir_str + "/repo_src_index.bin", db_dir_str + "/repo_src_files.txt");

        std::ofstream out_mapping(db_dir_str + "/repo_url_mapping.txt");
        if (out_mapping.is_open()) {
            for (int i = 0; i < g_sources_count; i++) {
                std::string base_url = g_sources[i]->url;
                if (!base_url.empty() && base_url.back() != '/') base_url += '/';
                std::stringstream ss(g_sources[i]->components);
                std::string component;
                while (ss >> component) {
                    if (std::string(g_sources[i]->type) == "deb") {
                        std::string url = base_url + "dists/" + g_sources[i]->suite + "/" + component + "/binary-" + G_ARCH + "/Packages.gz";
                        std::string decompressed = effective_lists_dir + "/" + normalize_url(url);
                        if (decompressed.size() > 3 && decompressed.substr(decompressed.size() - 3) == ".gz")
                            decompressed = decompressed.substr(0, decompressed.size() - 3);
                        out_mapping << "deb\t" << base_url << "\t" << decompressed << "\n";
                    } else if (std::string(g_sources[i]->type) == "deb-src") {
                        std::string url = base_url + "dists/" + g_sources[i]->suite + "/" + component + "/source/Sources.gz";
                        std::string decompressed = effective_lists_dir + "/" + normalize_url(url);
                        if (decompressed.size() > 3 && decompressed.substr(decompressed.size() - 3) == ".gz")
                            decompressed = decompressed.substr(0, decompressed.size() - 3);
                        out_mapping << "deb-src\t" << base_url << "\t" << decompressed << "\n";
                    }
                }
            }
            out_mapping.close();
            std::string mapping_path = db_dir_str + "/repo_url_mapping.txt";
            int fd = open(mapping_path.c_str(), O_WRONLY);
            if (fd != -1) { fsync(fd); close(fd); }
        }

        auto latest_versions = get_latest_versions();
        std::cout << "Checking for upgradable packages..." << std::endl;
        int upgradable_count = 0;
        if (runepkg_main_hash_table) {
            for (size_t i = 0; i < runepkg_main_hash_table->size; i++) {
                runepkg_hash_node_t *node = runepkg_main_hash_table->buckets[i];
                while (node) {
                    std::string name = node->data.package_name;
                    if (latest_versions.count(name)) {
                        if (runepkg_util_compare_versions(latest_versions[name].c_str(), node->data.version) > 0) {
                            std::cout << "  \033[1;33m[upgradable]\033[0m " << name << ": " << node->data.version << " -> " << latest_versions[name] << std::endl;
                            upgradable_count++;
                        }
                    }
                    node = node->next;
                }
            }
        }
        auto end_time = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);
        std::cout << "\033[1;32mUpdate complete!\033[0m Binary/Source indexes updated. " << upgradable_count
                  << " upgradable. Time: " << duration.count() / 1000.0 << "s" << std::endl;

        runepkg_storage_build_autocomplete_index();
        runepkg_resolver_harvest_graph(nullptr, nullptr);

        std::string eff_db_host = effective_db_dir_str();
        if (!eff_db_host.empty()) {
            std::string host_db_root = eff_db_host + "/host";
            std::string host_bin_graph = eff_db_host + "/runes_host.bin";
            if (runepkg_util_is_directory(host_db_root.c_str())) {
                runepkg_resolver_harvest_graph(host_db_root.c_str(), host_bin_graph.c_str());
            }
        }

        guard.commit();
        return 0;
    } catch (...) {
        std::cerr << "\033[1;31m[error]\033[0m Repository update encountered an internal exception." << std::endl;
        return -1;
    }
}

struct SearchResult {
    std::string name, version, arch, desc;
    bool installed = false;
};

extern "C" int runepkg_repo_search(const char *query) {
    try {
        if (!query || strlen(query) == 0) return -1;
        ensure_index_loaded(false);

        std::string q = query;
        std::transform(q.begin(), q.end(), q.begin(), ::tolower);
        std::cout << "Searching repository metadata..." << std::endl;
        std::map<std::string, SearchResult> results;

        for (const auto& filename : g_pkg_index.file_list) {
            std::ifstream infile(filename);
            if (!infile.is_open()) continue;
            std::string pkg_name, pkg_version, pkg_arch, pkg_desc, pkg_provides, line;
            while (std::getline(infile, line)) {
                if (line.empty() || line == "\r") {
                    if (!pkg_name.empty()) {
                        std::string combined = pkg_name + " " + pkg_desc + " " + pkg_provides;
                        std::transform(combined.begin(), combined.end(), combined.begin(), ::tolower);
                        if (combined.find(q) != std::string::npos) {
                            SearchResult res = {pkg_name, pkg_version, pkg_arch, pkg_desc, false};
                            if (runepkg_main_hash_table && runepkg_hash_search(runepkg_main_hash_table, pkg_name.c_str())) res.installed = true;
                            if (results.find(pkg_name) == results.end() ||
                                runepkg_util_compare_versions(pkg_version.c_str(), results[pkg_name].version.c_str()) > 0)
                                results[pkg_name] = res;
                        }
                        pkg_name.clear(); pkg_version.clear(); pkg_arch.clear(); pkg_desc.clear(); pkg_provides.clear();
                    }
                    continue;
                }
                if (line.compare(0, 9, "Package: ") == 0) {
                    pkg_name = line.substr(9);
                    if (!pkg_name.empty() && pkg_name.back() == '\r') pkg_name.pop_back();
                } else if (line.compare(0, 9, "Version: ") == 0) {
                    pkg_version = line.substr(9);
                    if (!pkg_version.empty() && pkg_version.back() == '\r') pkg_version.pop_back();
                } else if (line.compare(0, 14, "Architecture: ") == 0) {
                    pkg_arch = line.substr(14);
                    if (!pkg_arch.empty() && pkg_arch.back() == '\r') pkg_arch.pop_back();
                } else if (line.compare(0, 13, "Description: ") == 0) {
                    pkg_desc = line.substr(13);
                    if (!pkg_desc.empty() && pkg_desc.back() == '\r') pkg_desc.pop_back();
                } else if (line.compare(0, 10, "Provides: ") == 0) {
                    pkg_provides = line.substr(10);
                    if (!pkg_provides.empty() && pkg_provides.back() == '\r') pkg_provides.pop_back();
                }
            }
            if (!pkg_name.empty()) {
                std::string combined = pkg_name + " " + pkg_desc + " " + pkg_provides;
                std::transform(combined.begin(), combined.end(), combined.begin(), ::tolower);
                if (combined.find(q) != std::string::npos) {
                    SearchResult res = {pkg_name, pkg_version, pkg_arch, pkg_desc, false};
                    if (runepkg_main_hash_table && runepkg_hash_search(runepkg_main_hash_table, pkg_name.c_str())) res.installed = true;
                    if (results.find(pkg_name) == results.end() ||
                        runepkg_util_compare_versions(pkg_version.c_str(), results[pkg_name].version.c_str()) > 0)
                        results[pkg_name] = res;
                }
            }
        }
        for (const auto& pair : results) {
            const auto& res = pair.second;
            std::cout << "\033[1;32m" << res.name << "\033[0m/repo";
            if (res.installed) std::cout << " [\033[1;33minstalled\033[0m]";
            std::cout << " \033[1;33m" << res.version << "\033[0m " << res.arch << std::endl << "  " << res.desc << std::endl << std::endl;
        }
        if (results.empty()) std::cout << "No matches found for '" << query << "'." << std::endl;
        else std::cout << "Found " << results.size() << " matches." << std::endl;
        return 0;
    } catch (...) {
        return -1;
    }
}

static std::unordered_map<std::string, std::string> g_url_cache;
static std::mutex g_url_cache_mutex;

static std::string get_package_url(const char *pkg_name, bool is_source, uint32_t *out_offset, std::string *out_metafile) {
    if (!pkg_name || *pkg_name == '\0') return "";

    std::string cache_key = (is_source ? "src:" : "bin:") + std::string(pkg_name);
    if (!out_offset && !out_metafile) {
        std::lock_guard<std::mutex> lock(g_url_cache_mutex);
        if (g_url_cache.count(cache_key)) return g_url_cache[cache_key];
    }

    ensure_index_loaded(is_source);
    RepoIndex &idx_cache = is_source ? g_src_index : g_pkg_index;
    if (idx_cache.entries.empty()) return "";

    IndexEntry search_target;
    memset(&search_target, 0, sizeof(search_target));
    std::strncpy(search_target.name, pkg_name, 63);
    auto range = std::equal_range(idx_cache.entries.begin(), idx_cache.entries.end(), search_target);
    if (range.first == range.second) return "";

    auto best_it = range.first;
    if (std::next(range.first) != range.second) {
        std::string best_version;
        bool found_exact = false;
        for (auto it = range.first; it != range.second; ++it) {
            if (it->file_id >= idx_cache.file_list.size()) continue;
            std::ifstream meta(idx_cache.file_list[it->file_id]);
            if (!meta.is_open()) continue;
            meta.seekg(it->offset);
            std::string line, ver, real_name;
            while (std::getline(meta, line)) {
                if (line.empty() || line == "\r") break;
                if (line.compare(0, 9, "Package: ") == 0) {
                    real_name = line.substr(9);
                    if (!real_name.empty() && real_name.back() == '\r') real_name.pop_back();
                } else if (line.compare(0, 9, "Version: ") == 0) {
                    ver = line.substr(9);
                    if (!ver.empty() && ver.back() == '\r') ver.pop_back();
                }
            }

            if (real_name == pkg_name) {
                if (!found_exact || runepkg_util_compare_versions(ver.c_str(), best_version.c_str()) > 0) {
                    best_version = ver;
                    best_it = it;
                    found_exact = true;
                }
            } else if (!found_exact) {
                if (best_version.empty() || runepkg_util_compare_versions(ver.c_str(), best_version.c_str()) > 0) {
                    best_version = ver;
                    best_it = it;
                }
            }
        }
    }

    auto it = best_it;
    if (it->file_id >= idx_cache.file_list.size()) return "";
    if (out_offset) *out_offset = it->offset;
    if (out_metafile) *out_metafile = idx_cache.file_list[it->file_id];

    ensure_repo_mapping_loaded();
    std::string base_url = g_repo_mapping.mapping[idx_cache.file_list[it->file_id]];

    if (base_url.empty()) {
        for (int i = 0; i < g_sources_count; i++) {
            if (is_source && std::string(g_sources[i]->type) == "deb-src") { base_url = g_sources[i]->url; break; }
            else if (!is_source && std::string(g_sources[i]->type) == "deb") { base_url = g_sources[i]->url; break; }
        }
    }

    std::ifstream meta(idx_cache.file_list[it->file_id]);
    if (!meta.is_open()) return "";
    meta.seekg(it->offset);
    std::string rel_path, line;
    while (std::getline(meta, line)) {
        if (line.empty() || line == "\r") break;
        if (!is_source && line.compare(0, 10, "Filename: ") == 0) { rel_path = line.substr(10); break; }
        else if (is_source && line.compare(0, 11, "Directory: ") == 0) { rel_path = line.substr(11); break; }
    }
    if (!rel_path.empty() && rel_path.back() == '\r') rel_path.pop_back();

    if (base_url.empty()) return "";
    if (base_url.back() != '/') base_url += '/';
    std::string full_url = base_url + rel_path;
    if (!out_offset && !out_metafile && !full_url.empty()) {
        std::lock_guard<std::mutex> lock(g_url_cache_mutex);
        g_url_cache[cache_key] = full_url;
    }
    return full_url;
}

static PkgMetadata get_package_metadata(const std::string& pkg_name) {
    {
        std::lock_guard<std::mutex> lock(g_metadata_cache_mutex);
        if (g_metadata_cache.count(pkg_name)) return g_metadata_cache[pkg_name];
    }

    PkgMetadata meta_data;
    meta_data.name = pkg_name;
    uint32_t offset = 0;
    std::string meta_file;
    std::string url = get_package_url(pkg_name.c_str(), false, &offset, &meta_file);
    if (url.empty()) return meta_data;
    meta_data.url = url;
    meta_data.filename = url.substr(url.find_last_of('/') + 1);
    std::ifstream meta(meta_file);
    if (meta.is_open()) {
        meta.seekg(offset);
        std::string line;
        while (std::getline(meta, line)) {
            if (line.empty() || line == "\r") break;
            if (line.compare(0, 9, "Package: ") == 0) {
                meta_data.name = line.substr(9);
                if (!meta_data.name.empty() && meta_data.name.back() == '\r') meta_data.name.pop_back();
            } else if (line.compare(0, 9, "Version: ") == 0) {
                meta_data.version = line.substr(9);
                if (!meta_data.version.empty() && meta_data.version.back() == '\r') meta_data.version.pop_back();
            } else if (line.compare(0, 9, "Depends: ") == 0) {
                meta_data.depends = line.substr(9);
                if (!meta_data.depends.empty() && meta_data.depends.back() == '\r') meta_data.depends.pop_back();
            } else if (line.compare(0, 13, "Pre-Depends: ") == 0) {
                meta_data.pre_depends = line.substr(13);
                if (!meta_data.pre_depends.empty() && meta_data.pre_depends.back() == '\r') meta_data.pre_depends.pop_back();
            } else if (line.compare(0, 10, "Provides: ") == 0) {
                std::string prov = line.substr(10);
                if (!prov.empty() && prov.back() == '\r') prov.pop_back();
                if (meta_data.provides.empty()) meta_data.provides = prov;
                else meta_data.provides += ", " + prov;
            } else if (line.compare(0, 15, "Build-Depends: ") == 0) {
                meta_data.build_depends = line.substr(15);
                if (!meta_data.build_depends.empty() && meta_data.build_depends.back() == '\r') meta_data.build_depends.pop_back();
            } else if (line.compare(0, 21, "Build-Depends-Indep: ") == 0) {
                meta_data.build_depends_indep = line.substr(21);
                if (!meta_data.build_depends_indep.empty() && meta_data.build_depends_indep.back() == '\r') meta_data.build_depends_indep.pop_back();
            } else if (line.compare(0, 20, "Build-Depends-Arch: ") == 0) {
                meta_data.build_depends_arch = line.substr(20);
                if (!meta_data.build_depends_arch.empty() && meta_data.build_depends_arch.back() == '\r') meta_data.build_depends_arch.pop_back();
            } else if (line.compare(0, 11, "Conflicts: ") == 0) {
                meta_data.conflicts = line.substr(11);
                if (!meta_data.conflicts.empty() && meta_data.conflicts.back() == '\r') meta_data.conflicts.pop_back();
            } else if (line.compare(0, 8, "Breaks: ") == 0) {
                meta_data.breaks = line.substr(8);
                if (!meta_data.breaks.empty() && meta_data.breaks.back() == '\r') meta_data.breaks.pop_back();
            } else if (line.compare(0, 12, "Recommends: ") == 0) {
                meta_data.recommends = line.substr(12);
                if (!meta_data.recommends.empty() && meta_data.recommends.back() == '\r') meta_data.recommends.pop_back();
            } else if (line.compare(0, 10, "Suggests: ") == 0) {
                meta_data.suggests = line.substr(10);
                if (!meta_data.suggests.empty() && meta_data.suggests.back() == '\r') meta_data.suggests.pop_back();
            } else if (line.compare(0, 16, "Installed-Size: ") == 0) {
                meta_data.installed_size = line.substr(16);
                if (!meta_data.installed_size.empty() && meta_data.installed_size.back() == '\r') meta_data.installed_size.pop_back();
            } else if (line.compare(0, 8, "Source: ") == 0) {
                meta_data.source_name = line.substr(8);
                size_t space = meta_data.source_name.find(' ');
                if (space != std::string::npos) meta_data.source_name = meta_data.source_name.substr(0, space);
                if (!meta_data.source_name.empty() && meta_data.source_name.back() == '\r') meta_data.source_name.pop_back();
            } else if (line.compare(0, 6, "Size: ") == 0) {
                try { meta_data.size = std::stoull(line.substr(6)); } catch (...) { meta_data.size = 0; }
            } else if (line.compare(0, 13, "Description: ") == 0) {
                meta_data.description = line.substr(13);
                if (!meta_data.description.empty() && meta_data.description.back() == '\r') meta_data.description.pop_back();
            } else if (line.compare(0, 12, "Maintainer: ") == 0) {
                meta_data.maintainer = line.substr(12);
                if (!meta_data.maintainer.empty() && meta_data.maintainer.back() == '\r') meta_data.maintainer.pop_back();
            } else if (line.compare(0, 9, "Section: ") == 0) {
                meta_data.section = line.substr(9);
                if (!meta_data.section.empty() && meta_data.section.back() == '\r') meta_data.section.pop_back();
            } else if (line.compare(0, 10, "Priority: ") == 0) {
                meta_data.priority = line.substr(10);
                if (!meta_data.priority.empty() && meta_data.priority.back() == '\r') meta_data.priority.pop_back();
            } else if (line.compare(0, 10, "Homepage: ") == 0) {
                meta_data.homepage = line.substr(10);
                if (!meta_data.homepage.empty() && meta_data.homepage.back() == '\r') meta_data.homepage.pop_back();
            } else if (line.compare(0, 14, "Architecture: ") == 0) {
                meta_data.architecture = line.substr(14);
                if (!meta_data.architecture.empty() && meta_data.architecture.back() == '\r') meta_data.architecture.pop_back();
            }
        }
    }
    if (meta_data.source_name.empty()) meta_data.source_name = meta_data.name;

    {
        std::lock_guard<std::mutex> lock(g_metadata_cache_mutex);
        g_metadata_cache[pkg_name] = meta_data;
    }
    return meta_data;
}

static SourceMetadata get_source_package_metadata(const std::string& pkg_name) {
    SourceMetadata meta_data;
    meta_data.name = pkg_name;
    uint32_t offset = 0;
    std::string meta_file;
    std::string base_url = get_package_url(pkg_name.c_str(), true, &offset, &meta_file);

    if (base_url.empty()) {
        PkgMetadata bin_meta = get_package_metadata(pkg_name);
        if (!bin_meta.url.empty() && !bin_meta.source_name.empty() && bin_meta.source_name != pkg_name) {
            runepkg_log_verbose("Source package '%s' not found, falling back to source of binary '%s' -> '%s'\n",
                                pkg_name.c_str(), pkg_name.c_str(), bin_meta.source_name.c_str());
            base_url = get_package_url(bin_meta.source_name.c_str(), true, &offset, &meta_file);
            if (!base_url.empty()) meta_data.name = bin_meta.source_name;
        }
    }

    if (base_url.empty()) return meta_data;
    meta_data.base_url = base_url;
    std::ifstream meta(meta_file);
    if (meta.is_open()) {
        meta.seekg(offset);
        std::string line;
        bool in_files = false;
        while (std::getline(meta, line)) {
            if (line.empty() || line == "\r") break;
            if (line.compare(0, 9, "Package: ") == 0) {
                meta_data.name = line.substr(9);
                if (!meta_data.name.empty() && meta_data.name.back() == '\r') meta_data.name.pop_back();
            } else if (line.compare(0, 15, "Build-Depends: ") == 0 ||
                       line.compare(0, 20, "Build-Depends-Arch: ") == 0 ||
                       line.compare(0, 21, "Build-Depends-Indep: ") == 0) {
                size_t colon = line.find(':');
                std::string val = line.substr(colon + 1);
                if (!val.empty() && val.back() == '\r') val.pop_back();
                if (!meta_data.build_depends.empty()) meta_data.build_depends += ", ";
                meta_data.build_depends += val;
            } else if (line.compare(0, 7, "Files: ") == 0) {
                in_files = true;
            } else if (in_files && !line.empty() && line[0] == ' ') {
                std::stringstream ss(line);
                std::string hash, size_str, filename;
                ss >> hash >> size_str >> filename;
                if (!filename.empty()) {
                    try { meta_data.files.push_back({filename, static_cast<size_t>(std::stoull(size_str))}); }
                    catch (...) { meta_data.files.push_back({filename, 0}); }
                }
            } else if (in_files && !line.empty() && line[0] != ' ') {
                in_files = false;
            }
        }
    }
    return meta_data;
}

static bool runepkg_resolver_recover_and_retry_downloads(std::vector<DownloadTask>& tasks) {
    std::cout << "\n\033[1;33m[resolver]\033[0m Encountered download errors. Sifting through missing package-versions and cross-referencing downloaded cache..." << std::endl;

    const int MAX_RETRY_CYCLES = 5;
    for (int cycle = 1; cycle <= MAX_RETRY_CYCLES; ++cycle) {
        int missing_count = 0;
        for (auto& t : tasks) {
            if (!t.success) {
                if (runepkg_util_file_exists(t.dest_path.c_str())) {
                    struct stat st;
                    if (stat(t.dest_path.c_str(), &st) == 0 && (t.size == 0 || static_cast<size_t>(st.st_size) == t.size)) {
                        t.success = true;
                        continue;
                    }
                }
                missing_count++;
            }
        }

        if (missing_count == 0) {
            std::cout << "\033[1;32m[success]\033[0m All missing packages successfully cross-referenced and recovered from cache." << std::endl;
            return true;
        }

        std::cout << "  -> Cycle " << cycle << "/" << MAX_RETRY_CYCLES << ": Retrying " << missing_count << " missing/failed package(s)..." << std::endl;

        std::vector<std::future<bool>> retry_futures;
        ParallelExecutor pool(8);
        for (size_t idx = 0; idx < tasks.size(); idx++) {
            if (!tasks[idx].success) {
                retry_futures.push_back(pool.enqueue([&tasks, idx]() {
                    bool ok = download_file(tasks[idx].url, tasks[idx].dest_path, tasks[idx].size, tasks[idx].pkg_name, true);
                    tasks[idx].success = ok;
                    if (ok && runepkg_crypto_is_enabled()) {
                        download_file(tasks[idx].url + ".sig", tasks[idx].dest_path + ".sig", 0, tasks[idx].pkg_name + " (sig)", true);
                    }
                    return ok;
                }));
            }
        }

        int cycle_fails = 0;
        for (auto& f : retry_futures) {
            if (!f.get()) cycle_fails++;
        }

        if (cycle_fails == 0) {
            std::cout << "\033[1;32m[success]\033[0m All downloads recovered successfully after retry cycle " << cycle << "." << std::endl;
            return true;
        }

        if (cycle < MAX_RETRY_CYCLES) usleep(1000000 * cycle);
    }
    return false;
}

static bool check_inter_plan_conflict(const std::string& conflicts_str, const std::string& target_pkg, const std::string& target_ver) {
    if (conflicts_str.empty() || target_pkg.empty()) return false;

    char *copy = strdup(conflicts_str.c_str());
    if (!copy) return false;

    bool conflict_found = false;
    char *saveptr = NULL;
    char *token = strtok_r(copy, ",", &saveptr);
    while (token) {
        char *item = runepkg_util_trim_whitespace(token);
        if (item && item[0] != '\0') {
            char tpkg[128];
            char constraint[64];
            memset(tpkg, 0, sizeof(tpkg));
            memset(constraint, 0, sizeof(constraint));

            char *paren = strchr(item, '(');
            if (paren) {
                size_t name_len = static_cast<size_t>(paren - item);
                if (name_len >= sizeof(tpkg)) name_len = sizeof(tpkg) - 1;
                memcpy(tpkg, item, name_len);
                tpkg[name_len] = '\0';
                runepkg_util_safe_strncpy(constraint, paren, sizeof(constraint));
            } else {
                runepkg_util_safe_strncpy(tpkg, item, sizeof(tpkg));
            }

            char *t_trim = runepkg_util_trim_whitespace(tpkg);
            char *c_trim = runepkg_util_trim_whitespace(constraint);

            if (t_trim && strcmp(t_trim, target_pkg.c_str()) == 0) {
                bool co_installed = (runepkg_main_hash_table &&
                                     runepkg_hash_search(runepkg_main_hash_table, target_pkg.c_str()));
                if (!co_installed) {
                    if (c_trim && c_trim[0] != '\0') {
                        if (runepkg_util_check_version_constraint(target_ver.c_str(), c_trim) == 1) {
                            conflict_found = true;
                            break;
                        }
                    } else {
                        conflict_found = true;
                        break;
                    }
                }
            }
        }
        token = strtok_r(NULL, ",", &saveptr);
    }
    free(copy);
    return conflict_found;
}

static std::string get_arch_scoped_dest_path(const std::string& filename, const std::string& architecture) {
    size_t slash = filename.find_last_of('/');
    std::string base_file = (slash != std::string::npos) ? filename.substr(slash + 1) : filename;
    std::string pkg_arch = architecture;
    if (pkg_arch.empty()) pkg_arch = G_ARCH;
    std::string base_dir = std::string(g_download_dir ? g_download_dir : "/srv/lib/runepkg_dir/download_dir");
    std::string arch_dir = base_dir + "/" + pkg_arch;
    runepkg_util_create_dir_recursive(arch_dir.c_str(), 0755);
    return arch_dir + "/" + base_file;
}

extern "C" int runepkg_repo_install_multiple(const char **pkg_names, int count) {
    if (!pkg_names || count <= 0) return -1;
    std::string index_path = effective_db_dir_str() + "/runes_graph.bin";
    if (!runepkg_util_file_exists(index_path.c_str())) {
        std::cerr << "\033[1;31m[error]\033[0m Dependency graph not found. Please run 'runepkg update' first." << std::endl;
        return -1;
    }

    std::vector<RuneTargetPlan*> plans;
    size_t total_size = 0;
    std::unordered_set<std::string> unique_dest_files;
    std::vector<DownloadTask> tasks;

    std::cout << "\033[1;34m[runepkg]\033[0m Planning installation for " << count << " package(s)..." << std::endl;

    RuneTargetPlan *plan = nullptr;
    if (runepkg_resolver_get_install_plan_multiple(pkg_names, count, &plan) == 0 && plan) {
        plans.push_back(plan);
        for (int j = 0; j < plan->node_count; j++) {
            std::string pkg_name_raw = plan->nodes[j].package_name;
            size_t colon_pos = pkg_name_raw.find(':');
            std::string pkg_name = (colon_pos != std::string::npos) ? pkg_name_raw.substr(0, colon_pos) : pkg_name_raw;

            std::string filename = plan->nodes[j].binary_filename ? plan->nodes[j].binary_filename : "";
            PkgMetadata meta = get_package_metadata(pkg_name);
            if (filename.empty()) filename = meta.filename;

            if (!filename.empty()) {
                std::string dest_path = get_arch_scoped_dest_path(filename, meta.architecture);

                if (unique_dest_files.find(dest_path) == unique_dest_files.end()) {
                    unique_dest_files.insert(dest_path);
                    ensure_repo_mapping_loaded();
                    std::string url = get_package_url(pkg_name.c_str(), false, nullptr, nullptr);
                    if (!url.empty()) {
                        tasks.push_back({url, dest_path, pkg_name_raw, plan->nodes[j].download_size, false});
                        total_size += plan->nodes[j].download_size;
                    }
                }
            }
        }
    } else {
        std::cerr << "  -> \033[1;31mnot found\033[0m" << std::endl;
    }

    if (tasks.empty()) {
        std::cout << "All requested package dependencies are already satisfied or unavailable in repository." << std::endl;
        for (auto p : plans) runepkg_resolver_free_plan(p);
        return 0;
    }

    if (g_batch_planned_packages) {
        runepkg_hash_clear_table(g_batch_planned_packages);
        for (auto p : plans) {
            for (int j = 0; j < p->node_count; j++) {
                PkgInfo dummy;
                runepkg_pack_init_package_info(&dummy);
                dummy.package_name = strdup(p->nodes[j].package_name);
                if (p->nodes[j].version) dummy.version = strdup(p->nodes[j].version);
                runepkg_hash_add_package(g_batch_planned_packages, &dummy);
                runepkg_pack_free_package_info(&dummy);
            }
        }
    }

    bool preflight_conflict = false;
    for (auto p : plans) {
        for (int j = 0; j < p->node_count; j++) {
            char conflict_err[512];
            memset(conflict_err, 0, sizeof(conflict_err));
            std::string ver_str = p->nodes[j].version ? p->nodes[j].version : "";
            if (ver_str.empty()) {
                PkgMetadata meta = get_package_metadata(p->nodes[j].package_name);
                ver_str = meta.version;
            }
            if (runepkg_storage_check_conflict(p->nodes[j].package_name, ver_str.c_str(), conflict_err, sizeof(conflict_err)) == 1) {
                if (!g_force_mode) {
                    std::cerr << "\033[1;31m[conflict]\033[0m " << conflict_err << ". Use -f/--force to override." << std::endl;
                    preflight_conflict = true;
                } else {
                    std::cout << "\033[1;33m[override]\033[0m Overriding conflict: " << conflict_err << std::endl;
                }
            }
        }

        for (int a = 0; a < p->node_count; a++) {
            for (int b = a + 1; b < p->node_count; b++) {
                std::string name_a = p->nodes[a].package_name;
                std::string name_b = p->nodes[b].package_name;
                std::string ver_b = p->nodes[b].version ? p->nodes[b].version : "";
                PkgMetadata meta_a = get_package_metadata(name_a);
                if (!meta_a.conflicts.empty() && check_inter_plan_conflict(meta_a.conflicts, name_b, ver_b)) {
                    if (!g_force_mode) {
                        std::cerr << "\033[1;31m[conflict]\033[0m Proposed package '" << name_a
                                  << "' conflicts with proposed package '" << name_b << " (" << ver_b
                                  << ")'. Use -f/--force to override." << std::endl;
                        preflight_conflict = true;
                    } else {
                        std::cout << "\033[1;33m[override]\033[0m Overriding conflict: Proposed package '"
                                  << name_a << "' conflicts with proposed package '" << name_b << " (" << ver_b << ")'" << std::endl;
                    }
                }
            }
        }
    }

    if (preflight_conflict) {
        for (auto p : plans) runepkg_resolver_free_plan(p);
        return -1;
    }

    {
        int width = runepkg_util_get_terminal_width();
        int current_line_len = 2;
        std::cout << "  ";
        int i = 0;
        for (const auto& t : tasks) {
            if (current_line_len + static_cast<int>(t.pkg_name.length()) + 1 > width && i > 0) {
                std::cout << "\n  ";
                current_line_len = 2;
            }
            std::cout << t.pkg_name;
            current_line_len += static_cast<int>(t.pkg_name.length());
            if (i < static_cast<int>(tasks.size()) - 1) {
                std::cout << " ";
                current_line_len += 1;
            }
            i++;
        }
        char size_buf[64];
        std::cout << std::endl << std::endl << tasks.size() << " packages ("
                  << runepkg_util_format_size(static_cast<off_t>(total_size), size_buf, sizeof(size_buf))
                  << ") will be installed. Continue? [\033[1;33my\033[0m/\033[1;33mN\033[0m] ";
        std::fflush(stdout);
        char resp[16];
        bool confirmed = false;
        if (g_auto_confirm_deps) {
            std::cout << "\033[1;33my (auto)\033[0m" << std::endl;
            confirmed = true;
        } else if (std::fgets(resp, sizeof(resp), stdin) && (resp[0] == 'y' || resp[0] == 'Y')) {
            confirmed = true;
        }
        if (!confirmed) {
            for (auto p : plans) runepkg_resolver_free_plan(p);
            std::cout << "Installation cancelled." << std::endl;
            return -1;
        }
    }

    std::vector<std::future<bool>> futures;
    {
        std::lock_guard<std::mutex> lock(g_progress_mutex);
        g_finished_count = 0;
        g_completed_names.clear();
        g_active_downloads.clear();
        g_total_to_download = static_cast<int>(tasks.size());
    }

    ParallelExecutor pool(8);
    for (size_t idx = 0; idx < tasks.size(); idx++) {
        futures.push_back(pool.enqueue([&tasks, idx]() {
            bool ok = download_file(tasks[idx].url, tasks[idx].dest_path, tasks[idx].size, tasks[idx].pkg_name);
            tasks[idx].success = ok;
            if (ok && runepkg_crypto_is_enabled()) {
                download_file(tasks[idx].url + ".sig", tasks[idx].dest_path + ".sig", 0, tasks[idx].pkg_name + " (sig)", false);
            }
            return ok;
        }));
    }

    int fail_count = 0;
    for (size_t idx = 0; idx < tasks.size(); idx++) {
        if (!futures[idx].get()) fail_count++;
    }

    if (fail_count > 0) {
        if (runepkg_resolver_recover_and_retry_downloads(tasks)) {
            fail_count = 0;
        } else {
            fail_count = 0;
            for (size_t idx = 0; idx < tasks.size(); idx++) {
                if (!tasks[idx].success) fail_count++;
            }
        }
    }

    if (fail_count == 0) {
        std::cout << std::endl << "\033[1;32m[success]\033[0m Downloaded " << tasks.size() << " packages to "
                  << (g_download_dir ? g_download_dir : "/srv/lib/runepkg_dir/download_dir") << std::endl;
    } else {
        std::cout << std::endl << "\033[1;31m[error]\033[0m " << fail_count << " downloads failed." << std::endl;
    }

    if (fail_count > 0) {
        for (auto p : plans) runepkg_resolver_free_plan(p);
        return -1;
    }

    g_batch_mode = 1;
    int old_force = g_force_mode;
    g_force_mode = 1;

    if (g_batch_planned_packages) {
        runepkg_hash_clear_table(g_batch_planned_packages);
        for (auto p : plans) {
            for (int i = 0; i < p->node_count; i++) {
                PkgInfo dummy;
                runepkg_pack_init_package_info(&dummy);
                dummy.package_name = strdup(p->nodes[i].package_name);
                if (p->nodes[i].version) dummy.version = strdup(p->nodes[i].version);
                runepkg_hash_add_package(g_batch_planned_packages, &dummy);
                runepkg_pack_free_package_info(&dummy);
            }
        }
    }

    std::unordered_set<std::string> installed_in_this_pass;
    for (const auto& t : tasks) {
        if (!t.success || t.dest_path.empty()) continue;
        if (installed_in_this_pass.count(t.pkg_name)) continue;

        runepkg_install_batch_item(t.dest_path.c_str());
        installed_in_this_pass.insert(t.pkg_name);
    }

    g_force_mode = old_force;
    for (auto p : plans) runepkg_resolver_free_plan(p);
    g_batch_mode = 0;
    return 0;
}

extern "C" int runepkg_repo_install(const char *pkg_name) {
    return runepkg_repo_install_multiple(&pkg_name, 1);
}

extern "C" int runepkg_repo_package_exists(const char *pkg_name) {
    if (!pkg_name) return 0;
    std::string clean_pkg = pkg_name;
    size_t extra_pos = clean_pkg.find_first_of(":[<");
    if (extra_pos != std::string::npos) clean_pkg = clean_pkg.substr(0, extra_pos);
    size_t first = clean_pkg.find_first_not_of(" \t");
    if (first == std::string::npos) return 0;
    clean_pkg.erase(0, first);
    clean_pkg.erase(clean_pkg.find_last_not_of(" \t") + 1);
    std::string url = get_package_url(clean_pkg.c_str(), false, nullptr, nullptr);
    return !url.empty();
}

extern "C" char* runepkg_repo_get_candidate_version(const char *pkg_name) {
    if (!pkg_name) return NULL;
    std::string clean_pkg = pkg_name;
    size_t extra_pos = clean_pkg.find_first_of(":[<");
    if (extra_pos != std::string::npos) clean_pkg = clean_pkg.substr(0, extra_pos);
    size_t first = clean_pkg.find_first_not_of(" \t");
    if (first == std::string::npos) return NULL;
    clean_pkg.erase(0, first);
    clean_pkg.erase(clean_pkg.find_last_not_of(" \t") + 1);
    PkgMetadata meta = get_package_metadata(clean_pkg);
    if (meta.version.empty()) return NULL;
    return strdup(meta.version.c_str());
}

extern "C" int runepkg_repo_download_multiple(const char **pkg_names, int count, int recursive) {
    if (!pkg_names || count <= 0) return -1;
    TransactionContext tx_ctx;
    runepkg::RunepkgTransactionGuard guard(&tx_ctx, pkg_names[0] ? pkg_names[0] : "download", "1.0");
    runepkg::util::log_info("Starting repository download for " + std::to_string(count) + " packages");

    std::string index_path = effective_db_dir_str() + "/runes_graph.bin";
    if (!runepkg_util_file_exists(index_path.c_str())) {
        std::cerr << "\033[1;31m[error]\033[0m Dependency graph not found. Please run 'runepkg update' first." << std::endl;
        return -1;
    }

    std::vector<RuneTargetPlan*> plans;
    size_t total_size = 0;
    std::unordered_set<std::string> unique_dest_files;
    std::vector<DownloadTask> tasks;

    std::cout << "\033[1;34m[runepkg]\033[0m Planning download for " << count << " package(s)..." << std::endl;

    for (int i = 0; i < count; i++) {
        if (!pkg_names[i]) continue;
        RuneTargetPlan *plan = nullptr;

        if (runepkg_resolver_get_install_plan(pkg_names[i], &plan) == 0 && plan) {
            plans.push_back(plan);
            int start_j = recursive ? 0 : (plan->node_count > 0 ? plan->node_count - 1 : 0);
            for (int j = start_j; j < plan->node_count; j++) {
                std::string pkg_name = plan->nodes[j].package_name;
                std::string filename = plan->nodes[j].binary_filename ? plan->nodes[j].binary_filename : "";
                PkgMetadata meta = get_package_metadata(pkg_name);
                if (filename.empty()) filename = meta.filename;

                if (!filename.empty()) {
                    std::string dest_path = get_arch_scoped_dest_path(filename, meta.architecture);
                    if (unique_dest_files.find(dest_path) == unique_dest_files.end()) {
                        unique_dest_files.insert(dest_path);
                        ensure_repo_mapping_loaded();
                        std::string url = get_package_url(pkg_name.c_str(), false, nullptr, nullptr);
                        if (!url.empty()) {
                            tasks.push_back({url, dest_path, pkg_name, plan->nodes[j].download_size, false});
                            total_size += plan->nodes[j].download_size;
                        }
                    }
                }
            }
        } else {
            std::cerr << "  -> \033[1;31mnot found:\033[0m " << pkg_names[i] << std::endl;
        }
    }

    if (tasks.empty()) {
        for (auto p : plans) runepkg_resolver_free_plan(p);
        return 0;
    }

    if (recursive) {
        int width = runepkg_util_get_terminal_width();
        int current_line_len = 2;
        std::cout << "  ";
        int i = 0;
        for (const auto& t : tasks) {
            if (current_line_len + static_cast<int>(t.pkg_name.length()) + 1 > width && i > 0) {
                std::cout << "\n  ";
                current_line_len = 2;
            }
            std::cout << t.pkg_name;
            current_line_len += static_cast<int>(t.pkg_name.length());
            if (i < static_cast<int>(tasks.size()) - 1) {
                std::cout << " ";
                current_line_len += 1;
            }
            i++;
        }
        char size_buf[64];
        std::cout << std::endl << std::endl << tasks.size() << " packages ("
                  << runepkg_util_format_size(static_cast<off_t>(total_size), size_buf, sizeof(size_buf))
                  << ") will be downloaded. Continue? [\033[1;33my\033[0m/\033[1;33mN\033[0m] ";
        std::fflush(stdout);
        char resp[16];
        bool confirmed = false;
        if (g_auto_confirm_deps) {
            std::cout << "\033[1;33my (auto)\033[0m" << std::endl;
            confirmed = true;
        } else if (std::fgets(resp, sizeof(resp), stdin) && (resp[0] == 'y' || resp[0] == 'Y')) {
            confirmed = true;
        }
        if (!confirmed) {
            for (auto p : plans) runepkg_resolver_free_plan(p);
            std::cout << "Download cancelled." << std::endl;
            return -1;
        }
    }

    std::vector<std::future<bool>> futures;
    {
        std::lock_guard<std::mutex> lock(g_progress_mutex);
        g_finished_count = 0;
        g_completed_names.clear();
        g_active_downloads.clear();
        g_total_to_download = static_cast<int>(tasks.size());
    }
    ParallelExecutor pool(8);
    for (size_t idx = 0; idx < tasks.size(); idx++) {
        futures.push_back(pool.enqueue([&tasks, idx]() {
            bool ok = download_file(tasks[idx].url, tasks[idx].dest_path, tasks[idx].size, tasks[idx].pkg_name);
            tasks[idx].success = ok;
            if (ok && runepkg_crypto_is_enabled())
                download_file(tasks[idx].url + ".sig", tasks[idx].dest_path + ".sig", 0, tasks[idx].pkg_name + " (sig)", false);
            return ok;
        }));
    }

    int fail_count = 0;
    for (size_t idx = 0; idx < tasks.size(); idx++) if (!futures[idx].get()) fail_count++;

    if (fail_count > 0) {
        if (runepkg_resolver_recover_and_retry_downloads(tasks)) {
            fail_count = 0;
        } else {
            fail_count = 0;
            for (size_t idx = 0; idx < tasks.size(); idx++) if (!tasks[idx].success) fail_count++;
        }
    }

    if (fail_count == 0) {
        std::cout << std::endl << "\033[1;32m[success]\033[0m Downloaded " << tasks.size() << " packages to "
                  << (g_download_dir ? g_download_dir : "/srv/lib/runepkg_dir/download_dir") << std::endl;
        guard.commit();
    } else {
        std::cout << std::endl << "\033[1;31m[error]\033[0m " << fail_count << " downloads failed." << std::endl;
        runepkg::util::log_error(std::to_string(fail_count) + " package downloads failed", tx_ctx.log_dir);
    }

    for (auto p : plans) runepkg_resolver_free_plan(p);
    return (fail_count == 0) ? 0 : -1;
}

extern "C" char* runepkg_repo_download(const char *pkg_name, int recursive) {
    if (!pkg_name) return NULL;
    if (runepkg_repo_download_multiple(&pkg_name, 1, recursive) == 0) {
        PkgMetadata meta = get_package_metadata(pkg_name);
        if (meta.url.empty()) return NULL;
        std::string top_dest = get_arch_scoped_dest_path(meta.url, meta.architecture);
        return strdup(top_dest.c_str());
    }
    return NULL;
}

extern "C" int runepkg_repo_build_depends_download_multiple(const char **pkg_names, int count) {
    if (!pkg_names || count <= 0) return -1;
    std::string index_path = effective_db_dir_str() + "/runes_graph.bin";
    if (!runepkg_util_file_exists(index_path.c_str())) {
        std::cerr << "\033[1;31m[error]\033[0m Dependency graph not found. Please run 'runepkg update' first." << std::endl;
        return -1;
    }

    std::vector<RuneTargetPlan*> plans;
    size_t total_size = 0;
    std::unordered_set<std::string> unique_dest_files;
    std::vector<DownloadTask> tasks;

    std::cout << "\033[1;34m[runepkg]\033[0m Resolving binary build-dependencies..." << std::endl;

    for (int i = 0; i < count; i++) {
        if (!pkg_names[i]) continue;
        RuneTargetPlan *plan = nullptr;

        if (runepkg_resolver_resolve_target(pkg_names[i], &plan) == 0 && plan) {
            plans.push_back(plan);
            for (int j = 0; j < plan->node_count; j++) {
                std::string pkg_name = plan->nodes[j].package_name;
                std::string filename = plan->nodes[j].binary_filename ? plan->nodes[j].binary_filename : "";
                PkgMetadata meta = get_package_metadata(pkg_name);
                if (filename.empty()) filename = meta.filename;

                if (!filename.empty()) {
                    std::string dest_path = get_arch_scoped_dest_path(filename, meta.architecture);
                    if (unique_dest_files.find(dest_path) == unique_dest_files.end()) {
                        unique_dest_files.insert(dest_path);
                        ensure_repo_mapping_loaded();
                        std::string url = get_package_url(pkg_name.c_str(), false, nullptr, nullptr);
                        if (!url.empty()) {
                            tasks.push_back({url, dest_path, pkg_name, plan->nodes[j].download_size, false});
                            total_size += plan->nodes[j].download_size;
                        }
                    }
                }
            }
        } else {
            std::cerr << "  -> \033[1;31mnot found:\033[0m " << pkg_names[i] << std::endl;
        }
    }

    if (tasks.empty()) {
        for (auto p : plans) runepkg_resolver_free_plan(p);
        std::cout << "All build dependencies are already satisfied or not found." << std::endl;
        return 0;
    }

    int width = runepkg_util_get_terminal_width();
    int current_line_len = 2;
    std::cout << "  ";
    int display_idx = 0;
    for (const auto& t : tasks) {
        if (current_line_len + static_cast<int>(t.pkg_name.length()) + 1 > width && display_idx > 0) {
            std::cout << "\n  ";
            current_line_len = 2;
        }
        std::cout << t.pkg_name;
        current_line_len += static_cast<int>(t.pkg_name.length());
        if (display_idx < static_cast<int>(tasks.size()) - 1) {
            std::cout << " ";
            current_line_len += 1;
        }
        display_idx++;
    }
    char size_buf[64];
    std::cout << std::endl << std::endl << tasks.size() << " binary packages ("
              << runepkg_util_format_size(static_cast<off_t>(total_size), size_buf, sizeof(size_buf))
              << ") will be downloaded. Continue? [\033[1;33my\033[0m/\033[1;33mN\033[0m] ";
    std::fflush(stdout);
    char resp[16];
    bool confirmed = false;
    if (g_auto_confirm_deps) {
        std::cout << "\033[1;33my (auto)\033[0m" << std::endl;
        confirmed = true;
    } else if (std::fgets(resp, sizeof(resp), stdin) && (resp[0] == 'y' || resp[0] == 'Y')) {
        confirmed = true;
    }
    if (!confirmed) {
        for (auto p : plans) runepkg_resolver_free_plan(p);
        std::cout << "Download cancelled." << std::endl;
        return 0;
    }

    std::vector<std::future<bool>> futures;
    {
        std::lock_guard<std::mutex> lock(g_progress_mutex);
        g_finished_count = 0;
        g_completed_names.clear();
        g_active_downloads.clear();
        g_total_to_download = static_cast<int>(tasks.size());
    }
    ParallelExecutor pool(8);
    for (size_t idx = 0; idx < tasks.size(); idx++) {
        futures.push_back(pool.enqueue([&tasks, idx]() {
            bool ok = download_file(tasks[idx].url, tasks[idx].dest_path, tasks[idx].size, tasks[idx].pkg_name);
            tasks[idx].success = ok;
            if (ok && runepkg_crypto_is_enabled())
                download_file(tasks[idx].url + ".sig", tasks[idx].dest_path + ".sig", 0, tasks[idx].pkg_name + " (sig)", false);
            return ok;
        }));
    }
    int fail_count = 0;
    for (size_t idx = 0; idx < tasks.size(); idx++) if (!futures[idx].get()) fail_count++;
    if (fail_count == 0) {
        std::cout << std::endl << "\033[1;32m[success]\033[0m Downloaded " << tasks.size() << " packages to "
                  << (g_download_dir ? g_download_dir : "/srv/lib/runepkg_dir/download_dir") << std::endl;
    } else {
        std::cout << std::endl << "\033[1;31m[error]\033[0m " << fail_count << " downloads failed." << std::endl;
    }

    g_batch_mode = 1;
    if (installing_packages) {
        for (const auto& t : tasks) {
            PkgInfo dummy;
            runepkg_pack_init_package_info(&dummy);
            dummy.package_name = strdup(t.pkg_name.c_str());
            runepkg_hash_add_package(installing_packages, &dummy);
            runepkg_pack_free_package_info(&dummy);
        }
    }
    for (const auto& t : tasks) {
        if (!t.success) continue;
        runepkg_install_batch_item(t.dest_path.c_str());
    }

    for (auto p : plans) runepkg_resolver_free_plan(p);
    g_batch_mode = 0;
    return (fail_count == 0) ? 0 : -1;
}

extern "C" int runepkg_repo_build_depends_download(const char *pkg_name) {
    return runepkg_repo_build_depends_download_multiple(&pkg_name, 1);
}

extern "C" int runepkg_ext_upgrade(void) {
    std::cout << "\033[1;32m[runepkg]\033[0m Starting full system upgrade..." << std::endl;
    auto latest_versions = get_latest_versions();
    std::vector<std::string> to_upgrade;
    if (runepkg_main_hash_table) {
        for (size_t i = 0; i < runepkg_main_hash_table->size; i++) {
            runepkg_hash_node_t *node = runepkg_main_hash_table->buckets[i];
            while (node) {
                if (node->data.package_name && node->data.version) {
                    std::string name = node->data.package_name;
                    if (latest_versions.count(name) &&
                        runepkg_util_compare_versions(latest_versions[name].c_str(), node->data.version) > 0) {
                        to_upgrade.push_back(name);
                    }
                }
                node = node->next;
            }
        }
    }
    if (to_upgrade.empty()) {
        std::cout << "All packages are already up to date." << std::endl;
        return 0;
    }

    RuneTargetPlan *plan1 = nullptr;
    std::vector<const char*> pkgs_pass1;
    for (const auto& s : to_upgrade) pkgs_pass1.push_back(s.c_str());

    std::unordered_set<std::string> upgrade_set(to_upgrade.begin(), to_upgrade.end());

    if (runepkg_resolver_get_install_plan_multiple(pkgs_pass1.data(), static_cast<int>(pkgs_pass1.size()), &plan1) == 0 && plan1) {
        for (int i = 0; i < plan1->node_count; i++) {
            if (plan1->nodes[i].package_name) {
                std::string n_name = plan1->nodes[i].package_name;
                if (upgrade_set.find(n_name) == upgrade_set.end() && latest_versions.count(n_name)) {
                    PkgInfo *h_info = runepkg_main_hash_table ? runepkg_hash_search(runepkg_main_hash_table, n_name.c_str()) : NULL;
                    if (h_info && h_info->version &&
                        runepkg_util_compare_versions(latest_versions[n_name].c_str(), h_info->version) > 0) {
                        to_upgrade.push_back(n_name);
                        upgrade_set.insert(n_name);
                    }
                }
            }
        }
        runepkg_resolver_free_plan(plan1);
    }

    std::cout << "\033[1;34m[runepkg]\033[0m Found " << to_upgrade.size() << " package(s) to upgrade." << std::endl;

    std::vector<const char*> pkgs_final;
    for (const auto& s : to_upgrade) pkgs_final.push_back(s.c_str());

    int prev_force = g_force_mode;
    g_force_mode = 1;
    int res = runepkg_repo_install_multiple(pkgs_final.data(), static_cast<int>(pkgs_final.size()));
    g_force_mode = prev_force;
    return res;
}

extern "C" int runepkg_repo_info(const char *pkg_name) {
    if (!pkg_name) return -1;

    std::string index_path = effective_db_dir_str() + "/repo_index.bin";
    if (!runepkg_util_file_exists(index_path.c_str())) {
        std::cerr << "\033[1;31m[error]\033[0m Repository index not found. Please run 'runepkg update' first." << std::endl;
        return -1;
    }

    PkgMetadata meta = get_package_metadata(pkg_name);
    if (meta.url.empty()) {
        printf("'%s' not found... did you mean?\n\n", pkg_name);
        char suggestions[12][PATH_MAX];
        int count = runepkg_completion_get_repo_suggestions(pkg_name, suggestions, 12);
        if (count > 0) {
            const char *items[12];
            for (int i = 0; i < count; i++) items[i] = suggestions[i];
            runepkg_util_print_columns(items, count, "    ");
        }
        return -1;
    }

    printf("Package: %s\n", meta.name.c_str());
    printf("Version: %s\n", meta.version.empty() ? "(unknown)" : meta.version.c_str());
    printf("Architecture: %s\n", meta.architecture.empty() ? "(unknown)" : meta.architecture.c_str());
    printf("Maintainer: %s\n", meta.maintainer.empty() ? "(unknown)" : meta.maintainer.c_str());
    printf("Description: %s\n", meta.description.empty() ? "(unknown)" : meta.description.c_str());
    printf("Depends: %s\n", meta.depends.empty() ? "(none)" : meta.depends.c_str());
    if (!meta.pre_depends.empty()) printf("Pre-Depends: %s\n", meta.pre_depends.c_str());
    if (!meta.provides.empty()) printf("Provides: %s\n", meta.provides.c_str());
    if (!meta.build_depends.empty()) printf("Build-Depends: %s\n", meta.build_depends.c_str());
    if (!meta.build_depends_indep.empty()) printf("Build-Depends-Indep: %s\n", meta.build_depends_indep.c_str());
    if (!meta.build_depends_arch.empty()) printf("Build-Depends-Arch: %s\n", meta.build_depends_arch.c_str());
    if (!meta.conflicts.empty()) printf("Conflicts: %s\n", meta.conflicts.c_str());
    if (!meta.breaks.empty()) printf("Breaks: %s\n", meta.breaks.c_str());
    if (!meta.recommends.empty()) printf("Recommends: %s\n", meta.recommends.c_str());
    if (!meta.suggests.empty()) printf("Suggests: %s\n", meta.suggests.c_str());
    if (!meta.source_name.empty()) printf("Source: %s\n", meta.source_name.c_str());
    char size_buf[32];
    printf("Download-Size: %s\n", runepkg_util_format_size(static_cast<off_t>(meta.size), size_buf, sizeof(size_buf)));
    if (!meta.installed_size.empty()) {
        try {
            uint64_t inst_bytes = std::stoull(meta.installed_size) * 1024;
            char inst_buf[32];
            printf("Installed-Size: %s\n", runepkg_util_format_size(static_cast<off_t>(inst_bytes), inst_buf, sizeof(inst_buf)));
        } catch (...) {
            printf("Installed-Size: %s KB\n", meta.installed_size.c_str());
        }
    }
    printf("Section: %s\n", meta.section.empty() ? "(unknown)" : meta.section.c_str());
    printf("Priority: %s\n", meta.priority.empty() ? "(unknown)" : meta.priority.c_str());
    printf("Homepage: %s\n", meta.homepage.empty() ? "(unknown)" : meta.homepage.c_str());

    if (runepkg_main_hash_table) {
        PkgInfo *info = runepkg_hash_search(runepkg_main_hash_table, meta.name.c_str());
        if (info) printf("Status: installed (version %s)\n", info->version);
        else printf("Status: not installed\n");
    }
    return 0;
}

extern "C" int runepkg_repo_source_download_multiple(const char **pkg_names, int count) {
    if (!pkg_names || count <= 0) return -1;

    std::vector<SourceMetadata> all_meta;
    std::vector<std::string> missing_pkgs;

    for (int i = 0; i < count; i++) {
        SourceMetadata meta = get_source_package_metadata(pkg_names[i]);
        if (meta.base_url.empty()) {
            printf("  -> %-30s \033[1;31mnot found!\033[0m\n", pkg_names[i]);
            missing_pkgs.push_back(pkg_names[i]);
        } else {
            printf("  -> %-30s \033[1;32mfound\033[0m\n", pkg_names[i]);
            all_meta.push_back(meta);
        }
    }

    if (!missing_pkgs.empty()) {
        for (const auto& pkg : missing_pkgs) {
            std::cerr << "\033[1;31m[error]\033[0m Could not find source package metadata for '" << pkg << "'" << std::endl;
        }
        return -1;
    }
    if (all_meta.empty()) return -1;

    size_t total_size = 0;
    size_t total_files = 0;
    for (const auto& meta : all_meta) {
        for (const auto& sf : meta.files) total_size += sf.size;
        total_files += meta.files.size();
    }

    char size_buf[64];
    std::cout << "\033[1;34m[runepkg]\033[0m Downloading source package(s) ("
              << runepkg_util_format_size(static_cast<off_t>(total_size), size_buf, sizeof(size_buf)) << " total, "
              << total_files << " files)..." << std::endl;

    std::vector<std::future<bool>> futures;
    {
        std::lock_guard<std::mutex> lock(g_progress_mutex);
        g_finished_count = 0;
        g_completed_names.clear();
        g_active_downloads.clear();
        g_total_to_download = static_cast<int>(total_files);
    }

    if (!g_build_dir) {
        std::cerr << "\033[1;31m[error]\033[0m Build directory not configured." << std::endl;
        return -1;
    }
    runepkg_util_create_dir_recursive(g_build_dir, 0755);

    ParallelExecutor pool(8);
    for (const auto& meta : all_meta) {
        if (g_build_dir && !meta.name.empty()) {
            std::error_code ec;
            if (fs::exists(g_build_dir, ec)) {
                for (const auto& entry : fs::directory_iterator(g_build_dir, ec)) {
                    if (entry.is_directory(ec)) {
                        std::string dname = entry.path().filename().string();
                        std::string prefix = meta.name + "-";
                        if (dname == meta.name || dname.rfind(prefix, 0) == 0) {
                            std::cout << "  -> \033[1;33m[clean]\033[0m Purging polluted source workspace: " << dname << std::endl;
                            fs::remove_all(entry.path(), ec);
                        }
                    }
                }
            }
        }

        for (size_t idx = 0; idx < meta.files.size(); idx++) {
            std::string url = meta.base_url + "/" + meta.files[idx].filename;
            std::string dest = std::string(g_build_dir) + "/" + meta.files[idx].filename;
            size_t size = meta.files[idx].size;
            std::string filename = meta.files[idx].filename;
            futures.push_back(pool.enqueue([url, dest, size, filename]() {
                return download_file(url, dest, size, filename, true);
            }));
        }
    }

    int downloaded = 0;
    for (size_t idx = 0; idx < futures.size(); idx++) if (futures[idx].get()) downloaded++;

    if (downloaded == static_cast<int>(total_files)) {
        std::cout << std::endl << "\033[1;32m[success]\033[0m Downloaded " << downloaded << " files to " << g_build_dir << std::endl;
        runepkg_storage_build_autocomplete_index();
        return 0;
    }
    std::cout << std::endl << "\033[1;31m[error]\033[0m Failed to download source package files (" << downloaded << "/" << total_files << " ok)." << std::endl;
    return -1;
}

extern "C" int runepkg_repo_source_download(const char *pkg_name) {
    return runepkg_repo_source_download_multiple(&pkg_name, 1);
}

extern "C" int runepkg_repo_source_build_depends_download_multiple(const char **pkg_names, int count) {
    if (!pkg_names || count <= 0) return -1;
    std::vector<char*> allocated_names;

    for (int i = 0; i < count; i++) {
        if (!pkg_names[i]) continue;
        RuneTargetPlan *plan = nullptr;
        if (runepkg_resolver_resolve_target(pkg_names[i], &plan) == 0 && plan) {
            std::vector<const char*> build_srcs;
            std::unordered_set<std::string> seen;

            build_srcs.push_back(pkg_names[i]);
            seen.insert(pkg_names[i]);

            if (plan->node_count > 0 && plan->nodes[0].target_build_depends) {
                for (int k = 0; k < plan->nodes[0].target_build_depends_count; k++) {
                    if (plan->nodes[0].target_build_depends[k]) {
                        std::string bd_name = plan->nodes[0].target_build_depends[k];
                        if (seen.find(bd_name) == seen.end()) {
                            seen.insert(bd_name);
                            char *src_name = runepkg_repo_find_source_for_binary(bd_name.c_str());
                            if (src_name) {
                                allocated_names.push_back(src_name);
                                build_srcs.push_back(src_name);
                            } else {
                                build_srcs.push_back(plan->nodes[0].target_build_depends[k]);
                            }
                        }
                    }
                }
            } else {
                for (int j = 0; j < plan->node_count && j < 15; j++) {
                    if (plan->nodes[j].package_name && seen.find(plan->nodes[j].package_name) == seen.end()) {
                        seen.insert(plan->nodes[j].package_name);
                        build_srcs.push_back(plan->nodes[j].package_name);
                    }
                }
            }

            if (!build_srcs.empty()) {
                runepkg_repo_source_download_multiple(build_srcs.data(), static_cast<int>(build_srcs.size()));
            }
            runepkg_resolver_free_plan(plan);
        }
    }
    for (char *p : allocated_names) free(p);
    return 0;
}

extern "C" int runepkg_repo_source_build_depends_download(const char *pkg_name) {
    return runepkg_repo_source_build_depends_download_multiple(&pkg_name, 1);
}

extern "C" int runepkg_repo_source_depends_download_multiple(const char **pkg_names, int count) {
    if (!pkg_names || count <= 0) return -1;
    std::vector<char*> allocated_names;

    for (int i = 0; i < count; i++) {
        if (!pkg_names[i]) continue;
        RuneTargetPlan *plan = nullptr;
        if (runepkg_resolver_resolve_target(pkg_names[i], &plan) == 0 && plan) {
            std::vector<const char*> dep_srcs;
            std::unordered_set<std::string> seen;

            for (int j = 0; j < plan->node_count; j++) {
                if (plan->nodes[j].package_name && seen.find(plan->nodes[j].package_name) == seen.end()) {
                    seen.insert(plan->nodes[j].package_name);
                    char *src_name = runepkg_repo_find_source_for_binary(plan->nodes[j].package_name);
                    if (src_name) allocated_names.push_back(src_name);
                    dep_srcs.push_back(src_name ? src_name : plan->nodes[j].package_name);
                }
            }

            if (!dep_srcs.empty()) {
                runepkg_repo_source_download_multiple(dep_srcs.data(), static_cast<int>(dep_srcs.size()));
            }
            runepkg_resolver_free_plan(plan);
        }
    }
    for (char *p : allocated_names) free(p);
    return 0;
}

extern "C" int runepkg_repo_source_depends_download(const char *pkg_name) {
    return runepkg_repo_source_depends_download_multiple(&pkg_name, 1);
}

extern "C" char* runepkg_repo_find_source_for_binary(const char* bin_pkg_name) {
    if (!bin_pkg_name) return nullptr;
    SourceMetadata meta = get_source_package_metadata(bin_pkg_name);
    if (!meta.name.empty()) return strdup(meta.name.c_str());
    return strdup(bin_pkg_name);
}

extern "C" char* runepkg_repo_get_source_build_depends(const char* src_pkg_name) {
    if (!src_pkg_name) return nullptr;
    SourceMetadata meta = get_source_package_metadata(src_pkg_name);
    if (!meta.build_depends.empty()) return strdup(meta.build_depends.c_str());
    return nullptr;
}
