#ifndef OMNI_COMPLETION_H
#define OMNI_COMPLETION_H

#include "utility_portable.h"
#include <stdint.h>
#include <limits.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef AUTOCOMPLETE_HEADER_DEFINED
#define AUTOCOMPLETE_HEADER_DEFINED
typedef struct AutocompleteHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t entry_count;
    uint32_t string_table_offset;
    uint32_t strings_size;
} AutocompleteHeader;
#endif

int is_completion_trigger(char *argv[]);
int prefix_search_and_print(const char *prefix);
int repo_prefix_search_and_print(const char *prefix);
int repo_src_prefix_search_and_print(const char *prefix);
void complete_file_paths(const char *partial);
void complete_target_profiles(const char *partial);
void handle_binary_completion(const char *partial, const char *prev);
void handle_print_auto_pkgs(void);
int utility_completion_get_repo_suggestions(const char *search_name, char suggestions[][PATH_MAX], int max_suggestions);
#define omni_completion_get_repo_suggestions utility_completion_get_repo_suggestions

typedef int (*utility_complete_cb)(const char *candidate, unsigned char kind, void *ctx);

int omni_completion_query_bins(const char *prefix, utility_complete_cb cb, void *ctx);
int omni_completion_query_paths(const char *partial, utility_complete_cb cb, void *ctx);
void utility_completion_set_callback(utility_complete_cb cb, void *ctx, unsigned char kind);

#define runepkg_completion_query_bins omni_completion_query_bins
#define runepkg_completion_query_paths omni_completion_query_paths

#endif /* OMNI_COMPLETION_H */
