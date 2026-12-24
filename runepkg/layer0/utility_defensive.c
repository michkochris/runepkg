/******************************************************************************
- Filename:    utility_defensive.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Defensive execution wrappers, memory safety guards, and hardened system-level operations
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include "utility_portable.h"
#include "utility_defensive.h"
#include <ctype.h>
#include <stdarg.h>

static void defensive_err(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "ERROR: ");
    vfprintf(stderr, format, args);
    va_end(args);
}

static void defensive_sec_blocked(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "SECURITY: Blocked ");
    vfprintf(stderr, format, args);
    va_end(args);
}

/* Memory debugging globals */
#ifdef UTILITY_DEBUG_MEMORY
static size_t total_allocated = 0;
static size_t allocation_count = 0;
#endif

/* --- Secure Memory Management --- */

void* utility_secure_malloc(size_t size) {
    void* ptr;

    /* Validate size */
    if (size == 0) {
        defensive_err("Attempted to allocate 0 bytes\n");
        errno = EINVAL;
        return NULL;
    }
    
    if (size > UTILITY_MAX_ALLOC_SIZE) {
        defensive_err("Allocation size %lu exceeds maximum %d bytes\n",
                          (unsigned long)size, UTILITY_MAX_ALLOC_SIZE);
        errno = ENOMEM;
        return NULL;
    }
    
    /* Allocate and zero memory */
    (void)errno;
    ptr = malloc(size);
    if (!ptr) {
        int err = ENOMEM;
        defensive_err("Failed to allocate %lu bytes (errno: %d)\n", (unsigned long)size, err);
        return NULL;
    }
    
    /* Zero the memory for security */
    memset(ptr, 0, size);
    
#ifdef UTILITY_DEBUG_MEMORY
    total_allocated += size;
    allocation_count++;
    utility_util_log_debug("Allocated %lu bytes at %p (total: %lu)\n",
                          (unsigned long)size, ptr, (unsigned long)total_allocated);
#endif
    
    return ptr;
}

void* utility_secure_calloc(size_t count, size_t size) {
    size_t total_size;
    void* ptr;

    /* Check for overflow */
    if (count > 0 && size > SIZE_MAX / count) {
        defensive_err("Integer overflow in calloc: %lu * %lu\n", (unsigned long)count, (unsigned long)size);
        errno = ENOMEM;
        return NULL;
    }
    
    total_size = count * size;
    if (total_size > UTILITY_MAX_ALLOC_SIZE) {
        defensive_err("Calloc size %lu exceeds maximum %d bytes\n",
                          (unsigned long)total_size, UTILITY_MAX_ALLOC_SIZE);
        errno = ENOMEM;
        return NULL;
    }
    
    ptr = calloc(count, size);
    if (!ptr && total_size > 0) {
        defensive_err("Failed to calloc %lu elements of %lu bytes\n", (unsigned long)count, (unsigned long)size);
        return NULL;
    }
    
#ifdef UTILITY_DEBUG_MEMORY
    total_allocated += total_size;
    allocation_count++;
    utility_util_log_debug("Calloced %lu bytes at %p (total: %lu)\n",
                          (unsigned long)total_size, ptr, (unsigned long)total_allocated);
#endif
    
    return ptr;
}

void* utility_secure_realloc(void* ptr, size_t new_size) {
    void* new_ptr;

    if (new_size > UTILITY_MAX_ALLOC_SIZE) {
        defensive_err("Realloc size %lu exceeds maximum %d bytes\n",
                          (unsigned long)new_size, UTILITY_MAX_ALLOC_SIZE);
        errno = ENOMEM;
        return NULL;
    }
    
    new_ptr = realloc(ptr, new_size);
    if (!new_ptr && new_size > 0) {
        defensive_err("Failed to realloc to %lu bytes\n", (unsigned long)new_size);
        return NULL;
    }
    
#ifdef UTILITY_DEBUG_MEMORY
    utility_util_log_debug("Realloced %p to %lu bytes -> %p\n", ptr, (unsigned long)new_size, new_ptr);
#endif
    
    return new_ptr;
}

char* utility_secure_strdup(const char* str) {
    size_t len;
    char* dup;

    if (!str) {
        defensive_err("Attempted to strdup NULL string\n");
        errno = EINVAL;
        return NULL;
    }
    
    len = strlen(str);
    if (len > UTILITY_MAX_STRING_LEN) {
        defensive_err("String length %lu exceeds maximum %d\n",
                          (unsigned long)len, UTILITY_MAX_STRING_LEN);
        errno = ENOMEM;
        return NULL;
    }
    
    dup = utility_secure_malloc(len + 1);
    if (!dup) {
        return NULL;
    }
    
    memcpy(dup, str, len + 1);
    return dup;
}

char* utility_secure_strndup(const char* str, size_t max_len) {
    size_t len = 0;
    char* dup;

    if (!str) {
        defensive_err("Attempted to strndup NULL string\n");
        errno = EINVAL;
        return NULL;
    }
    
    if (max_len > UTILITY_MAX_STRING_LEN) {
        defensive_err("Max length %lu exceeds maximum %d\n",
                          (unsigned long)max_len, UTILITY_MAX_STRING_LEN);
        errno = ENOMEM;
        return NULL;
    }
    
    /* Find actual length, capped at max_len */
    while (len < max_len && str[len] != '\0') {
        len++;
    }
    
    dup = utility_secure_malloc(len + 1);
    if (!dup) {
        return NULL;
    }
    
    memcpy(dup, str, len);
    dup[len] = '\0';
    return dup;
}

void utility_secure_free(void* ptr_to_ptr, size_t size) {
    void **ptr = (void **)ptr_to_ptr; if (!ptr || !*ptr) {
        return;
    }
    
    /* Optional: Wipe memory for security */
    if (size > 0) {
        memset(*ptr, 0, size);
    }
    
#ifdef UTILITY_DEBUG_MEMORY
    utility_util_log_debug("Freeing %p (size: %lu)\n", *ptr, (unsigned long)size);
    allocation_count--;
#endif
    
    free(*ptr);
    *ptr = NULL;
}

/* --- Secure String Operations --- */

utility_error_t utility_defensive_secure_strcpy(char* dest, size_t dest_size, const char* src) {
    size_t src_len;

    if (!dest || !src) {
        defensive_err("NULL pointer in secure_strcpy\n");
        return UTILITY_ERROR_NULL_POINTER;
    }
    
    if (dest_size == 0) {
        defensive_err("Zero destination size in secure_strcpy\n");
        return UTILITY_ERROR_INVALID_SIZE;
    }
    
    src_len = strlen(src);
    if (src_len >= dest_size) {
        defensive_err("Source string too long for destination: %lu >= %lu\n",
                          (unsigned long)src_len, (unsigned long)dest_size);
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    
    memcpy(dest, src, src_len + 1);
    return UTILITY_SUCCESS;
}

utility_error_t utility_secure_strcat(char* dest, size_t dest_size, const char* src) {
    size_t dest_len;
    size_t src_len;

    if (!dest || !src) {
        defensive_err("NULL pointer in secure_strcat\n");
        return UTILITY_ERROR_NULL_POINTER;
    }
    
    if (dest_size == 0) {
        defensive_err("Zero destination size in secure_strcat\n");
        return UTILITY_ERROR_INVALID_SIZE;
    }
    
    dest_len = strlen(dest);
    src_len = strlen(src);
    
    if (dest_len >= dest_size) {
        defensive_err("Destination already full: %lu >= %lu\n", (unsigned long)dest_len, (unsigned long)dest_size);
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    
    if (dest_len + src_len >= dest_size) {
        defensive_err("Combined string too long: %lu + %lu >= %lu\n",
                          (unsigned long)dest_len, (unsigned long)src_len, (unsigned long)dest_size);
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    
    memcpy(dest + dest_len, src, src_len + 1);
    return UTILITY_SUCCESS;
}

char* utility_secure_path_concat(const char* dir, const char* file) {
    size_t dir_len;
    size_t file_len;
    int is_traversal = 0;
    size_t flen;
    int needs_slash;
    size_t total_len;
    char* full_path;
    utility_error_t err;

    if (!dir || !file) {
        defensive_err("NULL pointer in path concatenation\n");
        return NULL;
    }
    
    /* Normalize leading slashes or ./ from file path */
    while (file[0] == '/' || (file[0] == '.' && file[1] == '/')) {
        if (file[0] == '/') {
            while (*file == '/') file++;
        } else if (file[0] == '.' && file[1] == '/') {
            file += 2;
            while (*file == '/') file++;
        }
    }

    dir_len = strlen(dir);
    file_len = strlen(file);
    
    if (dir_len > UTILITY_MAX_PATH_LEN || file_len > UTILITY_MAX_PATH_LEN) {
        defensive_err("Path component too long: dir=%lu, file=%lu (max=%d)\n",
                          (unsigned long)dir_len, (unsigned long)file_len, UTILITY_MAX_PATH_LEN);
        return NULL;
    }
    
    /* Check for directory traversal attempts */
    if (strcmp(file, "..") == 0 || strncmp(file, "../", 3) == 0 ||
        strstr(file, "/../") != NULL) {
        is_traversal = 1;
    } else {
        flen = strlen(file);
        if (flen >= 3 && strcmp(file + flen - 3, "/..") == 0) is_traversal = 1;
    }

    if (is_traversal || strstr(file, "//")) {
        defensive_err("Suspicious file path: %s\n", file);
        return NULL;
    }
    
    needs_slash = (dir_len > 0 && dir[dir_len - 1] != '/');
    total_len = dir_len + file_len + (needs_slash ? 1 : 0) + 1;
    
    if (total_len > UTILITY_MAX_PATH_LEN) {
        defensive_err("Combined path too long: %lu > %d\n", (unsigned long)total_len, UTILITY_MAX_PATH_LEN);
        return NULL;
    }
    
    full_path = utility_secure_malloc(total_len);
    if (!full_path) {
        return NULL;
    }
    
    err = utility_defensive_secure_strcpy(full_path, total_len, dir);
    if (err != UTILITY_SUCCESS) {
        utility_secure_free((void*)&full_path, total_len);
        return NULL;
    }
    
    if (needs_slash) {
        err = utility_secure_strcat(full_path, total_len, "/");
        if (err != UTILITY_SUCCESS) {
            utility_secure_free((void*)&full_path, total_len);
            return NULL;
        }
    }
    
    err = utility_secure_strcat(full_path, total_len, file);
    if (err != UTILITY_SUCCESS) {
        utility_secure_free((void*)&full_path, total_len);
        return NULL;
    }
    
    return full_path;
}

char* utility_secure_sprintf(size_t max_len, const char* format, ...) {
    char* buffer;
    va_list args;
    int result;

    if (!format) {
        defensive_err("NULL format in secure_sprintf\n");
        return NULL;
    }
    
    if (max_len > UTILITY_MAX_STRING_LEN) {
        defensive_err("Max length %lu exceeds limit %d\n", (unsigned long)max_len, UTILITY_MAX_STRING_LEN);
        return NULL;
    }
    
    buffer = utility_secure_malloc(max_len + 1);
    if (!buffer) {
        return NULL;
    }
    
    va_start(args, format);
    result = vsnprintf(buffer, max_len + 1, format, args);
    va_end(args);
    
    if (result < 0 || (size_t)result > max_len) {
        defensive_err("sprintf formatting failed or truncated\n");
        utility_secure_free((void*)&buffer, max_len + 1);
        return NULL;
    }
    
    return buffer;
}

int utility_secure_snprintf(char* dest, size_t dest_size, const char* format, ...) {
    va_list args;
    int result;

    if (!dest || !format || dest_size == 0) {
        return -1;
    }

    va_start(args, format);
    result = vsnprintf(dest, dest_size, format, args);
    va_end(args);

    if (result < 0 || (size_t)result >= dest_size) {
        defensive_err("snprintf formatting failed or truncated\n");
        if (dest_size > 0) dest[dest_size - 1] = '\0';
        return -1;
    }

    return result;
}

/* --- Input Validation --- */

utility_error_t utility_validate_pointer(const void* ptr, const char* name) {
    if (!ptr) {
        defensive_sec_blocked("NULL pointer: %s\n", name ? name : "unknown");
        return UTILITY_ERROR_NULL_POINTER;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_validate_string(const char* str, size_t max_len, const char* name) {
    utility_error_t err = utility_validate_pointer(str, name);
    size_t len;
    if (err != UTILITY_SUCCESS) {
        return err;
    }
    
    len = strlen(str);
    if (len > max_len) {
        defensive_err("String %s too long: %lu > %lu\n",
                          name ? name : "unknown", (unsigned long)len, (unsigned long)max_len);
        return UTILITY_ERROR_SIZE_LIMIT;
    }
    
    return UTILITY_SUCCESS;
}

utility_error_t utility_validate_size(size_t size, size_t max_size, const char* name) {
    if (size > max_size) {
        defensive_err("Size %s too large: %lu > %lu\n",
                          name ? name : "unknown", (unsigned long)size, (unsigned long)max_size);
        return UTILITY_ERROR_SIZE_LIMIT;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_validate_file_count(int count) {
    if (count < 0) {
        defensive_err("Negative file count: %d\n", count);
        return UTILITY_ERROR_INVALID_INPUT;
    }
    
    if (count > UTILITY_MAX_FILE_COUNT) {
        defensive_err("File count too large: %d > %d\n", count, UTILITY_MAX_FILE_COUNT);
        return UTILITY_ERROR_SIZE_LIMIT;
    }
    
    return UTILITY_SUCCESS;
}

utility_error_t utility_validate_path(const char* path) {
    utility_error_t err = utility_validate_string(path, UTILITY_MAX_PATH_LEN, "path");
    if (err != UTILITY_SUCCESS) {
        return err;
    }
    
    /* Check for path traversal attacks */
    if (strstr(path, "..")) {
        if (strcmp(path, "..") == 0 || strncmp(path, "../", 3) == 0 ||
            strstr(path, "/../") != NULL) {
            defensive_sec_blocked("path traversal attempt: %s\n", path);
            return UTILITY_ERROR_INVALID_INPUT;
        }

        {
            size_t plen = strlen(path);
            if (plen >= 3 && strcmp(path + plen - 3, "/..") == 0) {
                defensive_sec_blocked("path traversal attempt: %s\n", path);
                return UTILITY_ERROR_INVALID_INPUT;
            }
        }
    }
    
    if (strstr(path, "//")) {
        defensive_sec_blocked("multiple slashes in path: %s\n", path);
        return UTILITY_ERROR_INVALID_INPUT;
    }

    return UTILITY_SUCCESS;
}

/* --- Secure File Operations --- */

char* utility_secure_read_file(const char* filepath, size_t max_size, size_t* out_size) {
    utility_error_t err = utility_validate_path(filepath);
    FILE* file;
    long file_size;
    char* buffer;
    size_t bytes_read;

    if (err != UTILITY_SUCCESS) {
        return NULL;
    }
    
    if (max_size > UTILITY_MAX_ALLOC_SIZE) {
        defensive_err("Max file size %lu exceeds limit %d\n", (unsigned long)max_size, UTILITY_MAX_ALLOC_SIZE);
        return NULL;
    }
    
    file = fopen(filepath, "rb");
    if (!file) {
        defensive_err("Failed to open file: %s (errno: %d)\n", filepath, errno);
        return NULL;
    }
    
    if (fseek(file, 0, SEEK_END) != 0) {
        defensive_err("Failed to seek to end of file: %s\n", filepath);
        fclose(file);
        return NULL;
    }
    
    file_size = ftell(file);
    if (file_size < 0) {
        defensive_err("Failed to get file size: %s\n", filepath);
        fclose(file);
        return NULL;
    }
    
    if ((size_t)file_size > max_size) {
        defensive_err("File too large: %ld > %lu\n", file_size, (unsigned long)max_size);
        fclose(file);
        return NULL;
    }
    
    rewind(file);
    
    buffer = utility_secure_malloc(file_size + 1);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    
    bytes_read = fread(buffer, 1, file_size, file);
    fclose(file);
    
    if (bytes_read != (size_t)file_size) {
        defensive_err("Failed to read complete file: %lu != %ld\n", (unsigned long)bytes_read, file_size);
        utility_secure_free((void*)&buffer, file_size + 1);
        return NULL;
    }
    
    buffer[file_size] = '\0';
    
    if (out_size) {
        *out_size = bytes_read;
    }
    
    return buffer;
}

/* --- Error Messages --- */

const char* utility_error_string(utility_error_t error) {
    switch (error) {
        case UTILITY_SUCCESS:
            return "Success";
        case UTILITY_ERROR:
            return "General error";
        case UTILITY_ERROR_NULL_POINTER:
            return "NULL pointer error";
        case UTILITY_ERROR_INVALID_SIZE:
            return "Invalid size error";
        case UTILITY_ERROR_MEMORY_ALLOCATION:
            return "Memory allocation error";
        case UTILITY_ERROR_BUFFER_OVERFLOW:
            return "Buffer overflow error";
        case UTILITY_ERROR_INVALID_INPUT:
            return "Invalid input error";
        case UTILITY_ERROR_SIZE_LIMIT:
            return "Size limit exceeded error";
        case UTILITY_ERR_NOT_IMPLEMENTED:
            return "Not implemented";
        case UTILITY_ERR_LIVE_ROOT_BLOCKED:
            return "Live root '/' blocked without explicit opt-in";
        case UTILITY_ERR_ARCH_MISMATCH:
            return "Architecture mismatch";
        case UTILITY_ERR_PROTOCOL:
            return "Protocol framing error";
        case UTILITY_ERR_TRUNCATED:
            return "Stream truncated before EOF";
        case UTILITY_ERR_CHECKSUM:
            return "Checksum verification failed";
        case UTILITY_ERR_NET:
            return "Network transport error";
        default:
            return "Unknown error";
    }
}

/* --- Defensive Validation Functions --- */

utility_error_t utility_defensive_check_critical_host_package(const char *pkg_name, const char *install_root) {
    (void)pkg_name;
    (void)install_root;
    return UTILITY_SUCCESS;
}

utility_error_t utility_defensive_validate_conflicts(const char *pkg_name, const char *pkg_version, char *error_buf, size_t err_size) {
    (void)pkg_name;
    (void)pkg_version;
    (void)error_buf;
    (void)err_size;
    return UTILITY_SUCCESS;
}

