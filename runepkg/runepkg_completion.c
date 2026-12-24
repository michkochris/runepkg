
/******************************************************************************
- Filename:    utility_completion.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Interactive command-line shell auto-completion engine for runepkg commands and package names
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_portable.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>
#include <libgen.h>
#include <glob.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <errno.h>
#include <ctype.h>

#include "runepkg_completion.h"
#include "runepkg_storage.h"
#include "runepkg_config.h"
#include "utility_utilities.h"
#include "utility_defensive.h"
#include "utility_nullmatter.h"
#include "utility_tri_pkg.h"

#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak)) int print_package_data_header(void) { return 0; }
#endif

static int g_completion_printed_count = 0;
static const int MAX_COMPLETION_RESULTS = 99;

static char g_completion_seen[256][PATH_MAX];
static int g_completion_seen_count = 0;

static char g_already_on_cmdline[128][PATH_MAX];
static int g_already_on_cmdline_count = 0;

static char g_current_partial[128] = {0};

typedef struct {
    const char *deb_arch;
    const char *gnu_triplet;
} MultiArchPair;

static const MultiArchPair g_multiarch_pairs[] = {
    { "amd64",     "x86_64-linux-gnu"       },
    { "arm64",     "aarch64-linux-gnu"      },
    { "armhf",     "arm-linux-gnueabihf"    },
    { "armel",     "arm-linux-gnueabi"      },
    { "riscv64",   "riscv64-linux-gnu"      },
    { "i386",      "i386-linux-gnu"         },
    { "loong64",   "loongarch64-linux-gnu"  },
    { "mips64el",  "mips64el-linux-gnuabi64"},
    { "mipsel",    "mipsel-linux-gnu"       },
    { "mips",      "mips-linux-gnu"         },
    { "ppc64el",   "powerpc64le-linux-gnu"  },
    { "ppc64",     "powerpc64-linux-gnu"    },
    { "powerpc",   "powerpc-linux-gnu"      },
    { "s390x",     "s390x-linux-gnu"        },
    { "sparc64",   "sparc64-linux-gnu"      },
    { "alpha",     "alpha-linux-gnu"        },
    { "arc",       "arc-linux-gnu"          },
    { "hppa",      "hppa-linux-gnu"         },
    { "ia64",      "ia64-linux-gnu"         },
    { "m68k",      "m68k-linux-gnu"         },
    { "sh4",       "sh4-linux-gnu"          },
    { "x32",       "x86_64-linux-gnux32"    }
};
static const int g_multiarch_pairs_count =
    (int)(sizeof(g_multiarch_pairs) / sizeof(g_multiarch_pairs[0]));

/* Layer 0 utility_tri_pkg_complete_line() handles COMP_LINE/COMP_POINT tokenization. */

static void normalize_candidate_name(char *dest, const char *src, size_t dest_size) {
    const char *p;
    size_t len;

    if (!src) { dest[0] = '\0'; return; }

    /* Preserve --target=<profile> and arch:triplet specs intact */
    if (strncmp(src, "--target=", 9) == 0 || strchr(src, ':') != NULL) {
        utility_secure_strcpy(dest, dest_size, src);
        return;
    }

    /* Strip constraints like " (= 2:9.2...)" or " (>= 1.0)" */
    p = strchr(src, ' ');
    if (p && p[1] == '(') {
        len = (size_t)(p - src);
        if (len >= dest_size) len = dest_size - 1;
        memcpy(dest, src, len);
        dest[len] = '\0';
    } else {
        /* Strip version from local DB entries like "vim-2:9.2..." */
        const char *ver_sep = utility_util_find_version_separator(src);
        if (ver_sep && ver_sep != src) {
            len = (size_t)(ver_sep - src);
            if (len >= dest_size) len = dest_size - 1;
            memcpy(dest, src, len);
            dest[len] = '\0';
        } else {
            utility_secure_strcpy(dest, dest_size, src);
        }
    }
}

static utility_complete_cb g_active_cb = NULL;
static void *g_active_ctx = NULL;
static unsigned char g_active_kind = 0;

void utility_completion_set_callback(utility_complete_cb cb, void *ctx, unsigned char kind) {
    g_active_cb = cb;
    g_active_ctx = ctx;
    g_active_kind = kind;
}

static void print_candidate(const char *name) {
    char norm[256];
    int i;

    if (g_completion_printed_count >= MAX_COMPLETION_RESULTS) return;
    if (!name || name[0] == '\0') return;

    normalize_candidate_name(norm, name, sizeof(norm));

    /* Safety: If normalization stripped the prefix the user is typing,
     * fallback to the full name to avoid breaking Bash completion. */
    if (g_current_partial[0] != '\0') {
        size_t plen = strlen(g_current_partial);
        if (strncmp(name, g_current_partial, plen) == 0 &&
            strncmp(norm, g_current_partial, plen) != 0) {
            utility_secure_strcpy(norm, sizeof(norm), name);
        }
    }

    /* 1. Filter out items already on the current command line (Lock Down) */
    for (i = 0; i < g_already_on_cmdline_count; i++) {
        if (strcmp(norm, g_already_on_cmdline[i]) == 0) return;
    }

    /* 2. Filter out duplicates (Visual Deduplication) */
    for (i = 0; i < g_completion_seen_count; i++) {
        if (strcmp(norm, g_completion_seen[i]) == 0) return;
    }

    /* 3. Add to seen list and print or emit to callback */
    if (g_completion_seen_count < 256) {
        utility_secure_strcpy(g_completion_seen[g_completion_seen_count++], PATH_MAX, norm);
    }

    if (g_active_cb) {
        if (g_active_cb(norm, g_active_kind, g_active_ctx) == 0) {
            g_completion_printed_count++;
        }
        return;
    }

    printf("%s\n", norm);
    g_completion_printed_count++;
}

static void emit_target_candidate(const char *spec, int with_eq_prefix) {
    (void)with_eq_prefix;
    if (!spec || spec[0] == '\0') return;
    print_candidate(spec);
}

int is_completion_trigger(char *argv[]) {
    (void)argv;
    return 1;
}

void complete_file_paths_ext(const char *partial, const char *extra_dir, const char *suffix_filter) {
    const char *prefix;
    int is_absolute;
    char dirbuf[PATH_MAX];
    const char *last_slash;
    const char *search_dir = ".";
    const char *match_prefix;
    DIR *d;
    const char *virtual_dirs[8];
    int num_v;
    size_t plen;
    int i;

    prefix = partial ? partial : "";
    is_absolute = (prefix[0] == '/');
    last_slash = strrchr(prefix, '/');
    match_prefix = prefix;

    if (last_slash) {
        size_t dirlen = (size_t)(last_slash - prefix);
        if (dirlen >= sizeof(dirbuf)) dirlen = sizeof(dirbuf) - 1;
        memcpy(dirbuf, prefix, dirlen);
        dirbuf[dirlen] = '\0';

        if (dirlen == 0 && prefix[0] == '/') {
            search_dir = "/";
        } else {
            search_dir = dirbuf[0] ? dirbuf : ".";
        }
        match_prefix = last_slash + 1;
    } else if (is_absolute) {
        search_dir = "/";
        match_prefix = prefix + 1;
    }

    d = opendir(search_dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            int is_dir_entry;
            int is_reg_entry;
            char full_path[PATH_MAX + 1024];
            struct stat st_entry;

            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            if (e->d_name[0] == '.' && match_prefix[0] != '.') continue;
            if (strncmp(e->d_name, match_prefix, strlen(match_prefix)) != 0) continue;

            is_dir_entry = (e->d_type == DT_DIR);
            is_reg_entry = (e->d_type == DT_REG);
            if (e->d_type == DT_UNKNOWN) {
                char full[PATH_MAX + 512];
                struct stat st2;
                snprintf(full, sizeof(full), "%.*s/%s", (int)(sizeof(full) - 258), search_dir, e->d_name);
                if (stat(full, &st2) == 0) {
                    is_dir_entry = S_ISDIR(st2.st_mode);
                    is_reg_entry = S_ISREG(st2.st_mode);
                }
            }

            if (suffix_filter && is_reg_entry) {
                size_t nlen = strlen(e->d_name);
                size_t slen = strlen(suffix_filter);
                if (nlen < slen || strcmp(e->d_name + nlen - slen, suffix_filter) != 0) continue;
            } else if (suffix_filter && !is_dir_entry) {
                continue;
            }

            snprintf(full_path, sizeof(full_path), "%.*s%s%s", (int)(sizeof(full_path) - 258), search_dir,
                     (search_dir[strlen(search_dir) - 1] == '/') ? "" : "/", e->d_name);

            if (stat(full_path, &st_entry) == 0) {
                int st_is_dir = S_ISDIR(st_entry.st_mode);
                int st_is_reg = S_ISREG(st_entry.st_mode);

                if (suffix_filter && st_is_reg) {
                    size_t nlen = strlen(e->d_name);
                    size_t slen = strlen(suffix_filter);
                    if (nlen < slen || strcmp(e->d_name + nlen - slen, suffix_filter) != 0) continue;
                }

                if (st_is_dir) {
                    if (last_slash) {
                        size_t sd_len = strlen(search_dir);
                        const char *sep = (sd_len > 0 && search_dir[sd_len - 1] == '/') ? "" : "/";
                        char buf[PATH_MAX + 256];
                        snprintf(buf, sizeof(buf), "%s%s%s/", search_dir, sep, e->d_name);
                        print_candidate(buf);
                    } else if (is_absolute) {
                        char buf[PATH_MAX + 256];
                        snprintf(buf, sizeof(buf), "/%s/", e->d_name);
                        print_candidate(buf);
                    } else {
                        char buf[PATH_MAX + 256];
                        snprintf(buf, sizeof(buf), "%s/", e->d_name);
                        print_candidate(buf);
                    }
                } else {
                    if (last_slash) {
                        size_t sd_len = strlen(search_dir);
                        const char *sep = (sd_len > 0 && search_dir[sd_len - 1] == '/') ? "" : "/";
                        char buf[PATH_MAX + 256];
                        snprintf(buf, sizeof(buf), "%s%s%s", search_dir, sep, e->d_name);
                        print_candidate(buf);
                    } else if (is_absolute) {
                        char buf[PATH_MAX + 256];
                        snprintf(buf, sizeof(buf), "/%s", e->d_name);
                        print_candidate(buf);
                    } else {
                        print_candidate(e->d_name);
                    }
                }
            }
        }
        closedir(d);
    }

    virtual_dirs[0] = g_utility_base_dir; virtual_dirs[1] = g_download_dir;
    virtual_dirs[2] = g_build_dir; virtual_dirs[3] = g_debs_dir;
    virtual_dirs[4] = "/var/lib/utility_dir/"; virtual_dirs[5] = "/var/lib/utility_dir/download_dir/";
    virtual_dirs[6] = "/var/lib/utility_dir/build_dir/"; virtual_dirs[7] = "/var/lib/utility_dir/debs/";
    num_v = 8;
    plen = strlen(prefix);

    for (i = 0; i < num_v; i++) {
        if (!virtual_dirs[i]) continue;

        if (strncmp(virtual_dirs[i], prefix, plen) == 0) {
            const char *remainder = virtual_dirs[i] + plen;

            if (*remainder == '\0') continue;

            {
                char segment[PATH_MAX];
                const char *remainder_start = (*remainder == '/') ? remainder + 1 : remainder;
                const char *next_slash = strchr(remainder_start, '/');

                if (next_slash) {
                    size_t seg_len = (size_t)(next_slash - virtual_dirs[i]) + 1;
                    utility_util_safe_strncpy(segment, virtual_dirs[i], seg_len + 1);
                    segment[seg_len] = '\0';
                    print_candidate(segment);
                } else {
                    char buf[PATH_MAX];
                    snprintf(buf, sizeof(buf), "%s/", virtual_dirs[i]);
                    print_candidate(buf);
                }
            }
        }
    }

    if (extra_dir && !is_absolute && !last_slash && prefix[0] != '\0') {
        DIR *ed = opendir(extra_dir);
        if (ed) {
            struct dirent *e;
            while ((e = readdir(ed)) != NULL) {
                char namebuf[PATH_MAX + 512];
                int is_dir_e;
                int is_reg_e;
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                if (strncmp(e->d_name, match_prefix, strlen(match_prefix)) != 0) continue;

                is_dir_e = (e->d_type == DT_DIR);
                is_reg_e = (e->d_type == DT_REG);
                if (e->d_type == DT_UNKNOWN) {
                    char full[PATH_MAX + 512];
                    struct stat st2;
                    snprintf(full, sizeof(full), "%.*s/%s", (int)(sizeof(full) - 258), extra_dir, e->d_name);
                    if (stat(full, &st2) == 0) {
                        is_dir_e = S_ISDIR(st2.st_mode);
                        is_reg_e = S_ISREG(st2.st_mode);
                    }
                }

                if (suffix_filter && is_reg_e) {
                    size_t nlen = strlen(e->d_name);
                    size_t slen = strlen(suffix_filter);
                    if (nlen < slen || strcmp(e->d_name + nlen - slen, suffix_filter) != 0) continue;
                } else if (suffix_filter && !is_dir_e) {
                    continue;
                }

                snprintf(namebuf, sizeof(namebuf), "%.*s/%s", (int)(sizeof(namebuf) - 258), extra_dir, e->d_name);
                {
                    struct stat st;
                    if (stat(namebuf, &st) == 0 && S_ISDIR(st.st_mode)) {
                        if (namebuf[strlen(namebuf) - 1] != '/') {
                            char buf2[PATH_MAX + 1024];
                            snprintf(buf2, sizeof(buf2), "%s/", namebuf);
                            print_candidate(buf2);
                        } else {
                            print_candidate(namebuf);
                        }
                    } else {
                        print_candidate(namebuf);
                    }
                }
            }
            closedir(ed);
        }
    }
}

void complete_file_paths(const char *partial) {
    complete_file_paths_ext(partial, NULL, NULL);
}

void complete_target_profiles(const char *partial) {
    const char *targets_dirs[4];
    int i;
    int with_eq_prefix = 0;
    const char *val_partial = partial ? partial : "";
    size_t val_len;

    /* Only prepend "--target=" when the caller's word (`partial`) already starts
     * with "--target=". If Bash split on '=' so `partial` is just the value after
     * '=', emit bare specs so Bash doesn't double "--target=--target=". */
    if (strncmp(val_partial, "--target=", 9) == 0) {
        with_eq_prefix = 1;
        val_partial += 9;
    }
    val_len = strlen(val_partial);

    targets_dirs[0] = "/etc/runepkg/targets/";
    targets_dirs[1] = "targets/";
    targets_dirs[2] = utility_config_resolve_path(NULL, 2);
    targets_dirs[3] = NULL;

    for (i = 0; i < 3; i++) {
        DIR *d;
        if (!targets_dirs[i]) continue;
        d = opendir(targets_dirs[i]);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_type == DT_REG || e->d_type == DT_LNK || e->d_type == DT_UNKNOWN) {
                    size_t len = strlen(e->d_name);
                    if (len > 5 && strcmp(e->d_name + len - 5, ".conf") == 0) {
                        char name[64];
                        utility_secure_strcpy(name, sizeof(name), e->d_name);
                        name[len - 5] = '\0';
                        if (val_len == 0 || strncmp(name, val_partial, val_len) == 0) {
                            emit_target_candidate(name, with_eq_prefix);
                        }
                    }
                }
            }
            closedir(d);
        }
    }
    if (targets_dirs[2]) free((void *)targets_dirs[2]);

    for (i = 0; i < g_multiarch_pairs_count; i++) {
        char pair_spec[128];
        snprintf(pair_spec, sizeof(pair_spec), "%s:%s",
                 g_multiarch_pairs[i].deb_arch,
                 g_multiarch_pairs[i].gnu_triplet);

        if (val_len == 0 ||
            strncmp(pair_spec, val_partial, val_len) == 0 ||
            strncmp(g_multiarch_pairs[i].deb_arch, val_partial, val_len) == 0 ||
            strncmp(g_multiarch_pairs[i].gnu_triplet, val_partial, val_len) == 0) {
            emit_target_candidate(pair_spec, with_eq_prefix);
        }
    }
}

static void check_rebuild_autocomplete_index(void) {
    char index_path[PATH_MAX];
    struct stat index_st, db_dir_st, build_dir_st, debs_dir_st, download_dir_st;
    int index_exists;
    int db_dir_stat;
    int build_dir_stat;
    int debs_dir_stat;
    int download_dir_stat;
    int needs_rebuild = 0;

    if (!g_utility_db_dir) return;
    snprintf(index_path, sizeof(index_path), "%s/utility_autocomplete.bin", g_utility_db_dir);

    index_exists = (stat(index_path, &index_st) == 0);
    db_dir_stat = stat(g_utility_db_dir, &db_dir_st);
    build_dir_stat = g_build_dir ? stat(g_build_dir, &build_dir_st) : -1;
    debs_dir_stat = g_debs_dir ? stat(g_debs_dir, &debs_dir_st) : -1;
    download_dir_stat = g_download_dir ? stat(g_download_dir, &download_dir_st) : -1;

    if (!index_exists) {
        needs_rebuild = 1;
    } else {
        if (db_dir_stat == 0 && db_dir_st.st_mtime > index_st.st_mtime) {
            needs_rebuild = 1;
        }
        if (build_dir_stat == 0 && build_dir_st.st_mtime > index_st.st_mtime) {
            needs_rebuild = 1;
        }
        if (debs_dir_stat == 0 && debs_dir_st.st_mtime > index_st.st_mtime) {
            needs_rebuild = 1;
        }
        if (download_dir_stat == 0 && download_dir_st.st_mtime > index_st.st_mtime) {
            needs_rebuild = 1;
        }
    }

    if (needs_rebuild) {
        utility_storage_build_autocomplete_index();
    }
}

int prefix_search_and_print_ext(const char *prefix, const char *suffix_filter) {
    char index_path[PATH_MAX];
    int fd;
    struct stat st;
    void *mapped;
    AutocompleteHeader *hdr;
    uint32_t *offsets;
    char *names;
    int low, high;
    int first_match = -1;
    int found = 0;
    char last_printed[PATH_MAX];
    size_t plen = prefix ? strlen(prefix) : 0;

    if (!g_utility_db_dir) return 0;
    snprintf(index_path, sizeof(index_path), "%s/utility_autocomplete.bin", g_utility_db_dir);

    check_rebuild_autocomplete_index();

    fd = open(index_path, O_RDONLY);
    if (fd < 0) return 0;

    if (fstat(fd, &st) < 0) { close(fd); return 0; }

    mapped = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) { close(fd); return 0; }

    hdr = (AutocompleteHeader *)mapped;
    if (hdr->magic != 0x52554E45) { munmap(mapped, st.st_size); close(fd); return 0; }

    offsets = (uint32_t *)((char *)mapped + sizeof(AutocompleteHeader));
    names = (char *)mapped + sizeof(AutocompleteHeader) + hdr->entry_count * sizeof(uint32_t);

    low = 0; high = hdr->entry_count - 1;
    if (plen > 0) {
        while (low <= high) {
            int mid = low + (high - low) / 2;
            char *current_name = names + offsets[mid];
            int cmp = strncmp(prefix, current_name, plen);
            if (cmp == 0) {
                first_match = mid; high = mid - 1;
            } else if (cmp < 0) {
                high = mid - 1;
            } else {
                low = mid + 1;
            }
        }
    } else {
        first_match = 0;
    }

    if (first_match == -1 && plen > 0 && low < (int)hdr->entry_count) {
        char *name = names + offsets[low];
        if (strncmp(prefix, name, plen) == 0) first_match = low;
    }

    memset(last_printed, 0, sizeof(last_printed));
    if (first_match != -1) {
        int i;
        for (i = first_match; i < (int)hdr->entry_count; i++) {
            char *name = names + offsets[i];
            int prefix_has_slash;
            int name_has_slash;

            if (plen > 0) {
                if (strncmp(prefix, name, plen) != 0) break;
            }
            if (g_completion_printed_count >= MAX_COMPLETION_RESULTS) break;

            prefix_has_slash = (prefix && strchr(prefix, '/') != NULL);
            name_has_slash = (strchr(name, '/') != NULL);

            if (plen > 0) {
                if (prefix_has_slash != name_has_slash) continue;
            }

            if (name_has_slash && prefix_has_slash) {
                const char *search_start = name + plen;
                const char *next_slash = strchr(search_start, '/');

                if (next_slash) {
                    char segment[PATH_MAX];
                    size_t seg_len = (next_slash - name) + 1;
                    if (seg_len < sizeof(segment)) {
                        utility_util_safe_strncpy(segment, name, seg_len + 1);
                        segment[seg_len] = '\0';
                        print_candidate(segment);
                        print_candidate(name);
                        found = 1;
                        continue;
                    }
                }
            }

            if (suffix_filter) {
                if (strcmp(suffix_filter, ":pkg") == 0) {
                    size_t nlen = strlen(name);
                    size_t clen = nlen;
                    if (clen > 0 && name[clen - 1] == '/') clen--;

                    if (clen > 4 && (strncmp(name + clen - 4, ".deb", 4) == 0 || strncmp(name + clen - 4, ".dsc", 4) == 0)) {
                        continue;
                    }
                    if (clen > 4 && strncmp(name + clen - 4, "-src", 4) == 0) {
                        continue;
                    }
                    print_candidate(name);
                    found = 1;
                    continue;
                }
                {
                    size_t nlen = strlen(name);
                    size_t slen = strlen(suffix_filter);
                    if (nlen >= slen && strcmp(name + nlen - slen, suffix_filter) == 0) {
                        print_candidate(name);
                        found = 1;
                    }
                }
            } else {
                print_candidate(name);
                found = 1;
            }
        }
    }

    munmap(mapped, st.st_size);
    close(fd);
    return found;
}

int prefix_search_and_print(const char *prefix) {
    return prefix_search_and_print_ext(prefix, NULL);
}

struct RepoIndexEntry {
    char name[64];
    uint32_t file_id;
    uint32_t offset;
};

int repo_generic_prefix_search(const char *prefix, const char *index_filename) {
    char index_path[PATH_MAX];
    int fd;
    struct stat st;
    void *mapped;
    uint32_t count;
    struct RepoIndexEntry *entries;
    int low, high;
    int first_match = -1;
    size_t prefix_len = prefix ? strlen(prefix) : 0;

    if (!g_utility_db_dir) return 0;
    snprintf(index_path, sizeof(index_path), "%s/%s", g_utility_db_dir, index_filename);

    fd = open(index_path, O_RDONLY);
    if (fd < 0) return 0;

    if (fstat(fd, &st) < 0) { close(fd); return 0; }
    if (st.st_size < (off_t)sizeof(uint32_t)) { close(fd); return 0; }

    mapped = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) { close(fd); return 0; }

    count = *(uint32_t *)mapped;
    entries = (struct RepoIndexEntry *)((char *)mapped + sizeof(uint32_t));

    low = 0; high = (int)count - 1;

    if (prefix_len > 0) {
        while (low <= high) {
            int mid = low + (high - low) / 2;
            int cmp = strncmp(prefix, entries[mid].name, prefix_len);
            if (cmp == 0) {
                first_match = mid;
                high = mid - 1;
            } else if (cmp < 0) {
                high = mid - 1;
            } else {
                low = mid + 1;
            }
        }
    } else {
        first_match = 0;
    }

    if (first_match != -1) {
        int i;
        for (i = first_match; i < (int)count; i++) {
            if (prefix_len > 0 && strncmp(prefix, entries[i].name, prefix_len) != 0) break;
            if (g_completion_printed_count >= MAX_COMPLETION_RESULTS) break;
            print_candidate(entries[i].name);
        }
    }

    munmap(mapped, st.st_size);
    close(fd);
    return (first_match != -1) ? 1 : 0;
}

int utility_completion_get_repo_suggestions(const char *search_name, char suggestions[][PATH_MAX], int max_suggestions) {
    char index_path[PATH_MAX];
    int fd;
    struct stat st;
    void *mapped;
    uint32_t count;
    struct RepoIndexEntry *entries;
    int found = 0;
    char last_added[64];
    uint32_t i;

    if (!search_name || !suggestions || max_suggestions <= 0 || !g_utility_db_dir) return 0;

    snprintf(index_path, sizeof(index_path), "%s/repo_index.bin", g_utility_db_dir);

    fd = open(index_path, O_RDONLY);
    if (fd < 0) return 0;

    if (fstat(fd, &st) < 0) { close(fd); return 0; }
    if (st.st_size < (off_t)sizeof(uint32_t)) { close(fd); return 0; }

    mapped = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) { close(fd); return 0; }

    count = *(uint32_t *)mapped;
    entries = (struct RepoIndexEntry *)((char *)mapped + sizeof(uint32_t));

    memset(last_added, 0, sizeof(last_added));

    for (i = 0; i < count && found < max_suggestions; i++) {
        if (strncmp(entries[i].name, search_name, strlen(search_name)) == 0) {
            if (strcmp(last_added, entries[i].name) != 0) {
                utility_util_safe_strncpy(suggestions[found], entries[i].name, PATH_MAX);
                utility_util_safe_strncpy(last_added, entries[i].name, sizeof(last_added));
                found++;
            }
        }
    }

    if (found < max_suggestions) {
        for (i = 0; i < count && found < max_suggestions; i++) {
            if (strncmp(entries[i].name, search_name, strlen(search_name)) == 0) continue;

            if (strstr(entries[i].name, search_name) != NULL) {
                if (strcmp(last_added, entries[i].name) != 0) {
                    int already = 0;
                    int k;
                    for (k = 0; k < found; k++) {
                        if (strcmp(suggestions[k], entries[i].name) == 0) { already = 1; break; }
                    }
                    if (already) continue;

                    utility_util_safe_strncpy(suggestions[found], entries[i].name, PATH_MAX);
                    found++;
                }
            }
        }
    }

    munmap(mapped, st.st_size);
    close(fd);
    return found;
}

int repo_prefix_search_and_print(const char *prefix) {
    return repo_generic_prefix_search(prefix, "repo_index.bin");
}

int repo_src_prefix_search_and_print(const char *prefix) {
    return repo_generic_prefix_search(prefix, "repo_src_index.bin");
}

void handle_binary_completion(const char *partial, const char *prev) {
    const char *comp_line = getenv("COMP_LINE");
    const char *comp_point_s = getenv("COMP_POINT");
    char synth_line[1024];
    size_t comp_point;
    utility_tri_cfg_t tcfg;

    if (!partial) partial = "";
    if (!prev) prev = "";

    if (!comp_line || comp_line[0] == '\0') {
        if (prev[0] != '\0' && strcmp(prev, "runepkg") != 0) {
            snprintf(synth_line, sizeof(synth_line), "runepkg %s %s", prev, partial);
        } else {
            snprintf(synth_line, sizeof(synth_line), "runepkg %s", partial);
        }
        comp_line = synth_line;
        comp_point = strlen(comp_line);
    } else {
        comp_point = strlen(comp_line);
        if (comp_point_s && comp_point_s[0] != '\0') {
            comp_point = (size_t)strtoul(comp_point_s, NULL, 10);
        }
    }

    if (utility_tri_cfg_load_default(&tcfg) != UTILITY_SUCCESS) {
        utility_tri_cfg_init(&tcfg);
    }
    if (g_target_sysroot && g_target_sysroot[0] != '\0') {
        (void)utility_tri_cfg_set_kv(&tcfg, "target_root", g_target_sysroot, NULL);
    }

    (void)utility_tri_pkg_complete_line(
        &tcfg,
        UTILITY_DISTRO_DEBIAN,
        UTILITY_COMPLETE_MODE_RUNEPKG,
        comp_line,
        comp_point,
        99U,
        stdout
    );
}

void handle_print_autopool(void) {
    char index_path[PATH_MAX];
    int fd;
    struct stat st;
    void *mapped;
    AutocompleteHeader *hdr;
    uint32_t *offsets;
    char *names;
    uint32_t count;
    size_t max_len = 0;
    uint32_t i_val;

    check_rebuild_autocomplete_index();
    print_package_data_header();
    printf("Listing consolidated autocomplete pool entries...\n");

    if (!g_utility_db_dir) {
        printf("Error: runepkg database directory not configured.\n");
        return;
    }
    snprintf(index_path, sizeof(index_path), "%s/utility_autocomplete.bin", g_utility_db_dir);

    fd = open(index_path, O_RDONLY);
    if (fd < 0) {
        printf("Error: Autocomplete index not found: %s\n", index_path);
        return;
    }

    if (fstat(fd, &st) < 0) {
        printf("Error: Cannot stat index file.\n");
        close(fd);
        return;
    }

    mapped = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        printf("Error: Cannot mmap index file.\n");
        close(fd);
        return;
    }

    hdr = (AutocompleteHeader *)mapped;
    if (hdr->magic != 0x52554E45) {
        printf("Error: Invalid index file magic.\n");
        munmap(mapped, st.st_size);
        close(fd);
        return;
    }

    offsets = (uint32_t *)((char *)mapped + sizeof(AutocompleteHeader));
    names = (char *)mapped + sizeof(AutocompleteHeader) + hdr->entry_count * sizeof(uint32_t);

    count = hdr->entry_count;
    for (i_val = 0; i_val < count; i_val++) {
        size_t len = strlen(names + offsets[i_val]);
        if (len > max_len) max_len = len;
    }

    if (count > 0) {
        struct winsize w;
        int width = 80;
        int col_width;
        int cols;
        int rows;
        int r;

        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0) {
            width = w.ws_col;
        }

        col_width = (int)max_len + 2;
        cols = width / col_width;
        if (cols < 1) cols = 1;

        rows = (count + cols - 1) / cols;
        for (r = 0; r < rows; r++) {
            int c;
            for (c = 0; c < cols; c++) {
                int idx = r * cols + c;
                if ((uint32_t)idx < count) {
                    printf("%-*s", (int)col_width, names + offsets[idx]);
                }
            }
            printf("\n");
        }
    }

    munmap(mapped, st.st_size);
    close(fd);
}

/* ============================================================================
 * Dual-Pipeline FFI Entry Points (Called by omniash / omni_nebula.cc)
 * ============================================================================ */

int omni_completion_query_bins(const char *prefix, utility_complete_cb cb, void *ctx) {
    const char *path_env;
    char path_copy[4096];
    char *dir_tok;
    size_t plen;
    int count;

    if (!prefix || !cb) return -1;
    path_env = getenv("PATH");
    if (!path_env || path_env[0] == '\0') return 0;

    plen = strlen(prefix);
    utility_secure_strcpy(path_copy, sizeof(path_copy), path_env);

    count = 0;
    dir_tok = strtok(path_copy, ":");
    while (dir_tok != NULL) {
        DIR *d = opendir(dir_tok);
        if (d != NULL) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                char full[PATH_MAX];
                if (ent->d_name[0] == '.') continue;
                if (plen > 0 && strncmp(ent->d_name, prefix, plen) != 0) continue;

                snprintf(full, sizeof(full), "%s/%s", dir_tok, ent->d_name);
                if (access(full, X_OK) == 0) {
                    count++;
                    if (cb(ent->d_name, 2 /* OMNI_CAND_BIN */, ctx) != 0) {
                        closedir(d);
                        return count;
                    }
                }
            }
            closedir(d);
        }
        dir_tok = strtok(NULL, ":");
    }
    return count;
}

int omni_completion_query_paths(const char *partial, utility_complete_cb cb, void *ctx) {
    if (!partial || !cb) return -1;

    g_completion_printed_count = 0;
    g_completion_seen_count = 0;
    g_already_on_cmdline_count = 0;
    utility_secure_strcpy(g_current_partial, sizeof(g_current_partial), partial);

    utility_completion_set_callback(cb, ctx, 3 /* OMNI_CAND_PATH */);
    complete_file_paths(partial);
    utility_completion_set_callback(NULL, NULL, 3 /* OMNI_CAND_PATH */);

    return g_completion_printed_count;
}