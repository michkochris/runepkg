/******************************************************************************
- Filename:    utility_tri_pkg.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 pure C89 Tri-Distro Package Engine Dispatcher,
               Binary-Neutral LE Stores (pkginfo.bin, installed_pkg.bin,
               mmap autocomplete.bin / installed_autocomplete.bin),
               ELF e_machine Cross-Arch Guard, FHS/ld Symlink Reconciler,
               and Pluggable White-Hat UI Theme Hook.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg.h"
#include "utility_tri_pkg_internal.h"
#include <ctype.h>
#include <dirent.h>
#include <sys/mman.h>

/* ELF e_machine constants */
#define TRI_EM_386      3U
#define TRI_EM_ARM      40U
#define TRI_EM_X86_64   62U
#define TRI_EM_AARCH64  183U
#define TRI_EM_RISCV    243U

/* Binary-neutral 16-byte file header size and magic markers */
#define TRI_BIN_HDR_SIZE     16U
#define TRI_PKGINFO_REC_SIZE 560U
#define TRI_INSTPKG_REC_SIZE 496U

static const unsigned char g_pkginfo_magic[4]   = { 'A', 'U', 'P', 'I' };
static const unsigned char g_installed_magic[4] = { 'A', 'U', 'I', 'P' };
static const unsigned char g_ac_magic[4]        = { 'A', 'U', 'A', 'C' };

/* Canonical Little-Endian serialization helpers (zero host-endian assumptions) */
static void ut_put_le32(unsigned char *dst, uint32_t v) {
    dst[0] = (unsigned char)(v & 0xFFU);
    dst[1] = (unsigned char)((v >> 8) & 0xFFU);
    dst[2] = (unsigned char)((v >> 16) & 0xFFU);
    dst[3] = (unsigned char)((v >> 24) & 0xFFU);
}

static uint32_t ut_get_le32(const unsigned char *src) {
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void ut_put_le64(unsigned char *dst, uint64_t v) {
    ut_put_le32(dst, (uint32_t)(v & 0xFFFFFFFFUL));
    ut_put_le32(dst + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFUL));
}

static uint64_t ut_get_le64(const unsigned char *src) {
    uint64_t lo = (uint64_t)ut_get_le32(src);
    uint64_t hi = (uint64_t)ut_get_le32(src + 4);
    return lo | (hi << 32);
}

static void ut_encode_pkg_record(unsigned char out[TRI_PKGINFO_REC_SIZE], const utility_pkg_record_t *rec) {
    memset(out, 0, TRI_PKGINFO_REC_SIZE);
    memcpy(out + 0,   rec->name,     UTILITY_PKG_NAME_MAX);
    memcpy(out + 128, rec->version,  UTILITY_PKG_VER_MAX);
    memcpy(out + 192, rec->arch,     UTILITY_PKG_ARCH_MAX);
    memcpy(out + 224, rec->filename, UTILITY_PKG_FILE_MAX);
    memcpy(out + 480, rec->sha256,   65);
    /* bytes 545..551 remain zeroed padding */
    ut_put_le64(out + 552, rec->size);
}

static void ut_decode_pkg_record(const unsigned char in[TRI_PKGINFO_REC_SIZE], utility_pkg_record_t *rec) {
    memset(rec, 0, sizeof(*rec));
    memcpy(rec->name,     in + 0,   UTILITY_PKG_NAME_MAX);
    rec->name[UTILITY_PKG_NAME_MAX - 1] = '\0';
    memcpy(rec->version,  in + 128, UTILITY_PKG_VER_MAX);
    rec->version[UTILITY_PKG_VER_MAX - 1] = '\0';
    memcpy(rec->arch,     in + 192, UTILITY_PKG_ARCH_MAX);
    rec->arch[UTILITY_PKG_ARCH_MAX - 1] = '\0';
    memcpy(rec->filename, in + 224, UTILITY_PKG_FILE_MAX);
    rec->filename[UTILITY_PKG_FILE_MAX - 1] = '\0';
    memcpy(rec->sha256,   in + 480, 65);
    rec->sha256[64] = '\0';
    rec->size = ut_get_le64(in + 552);
}

static void ut_encode_installed_record(
    unsigned char out[TRI_INSTPKG_REC_SIZE],
    const utility_installed_record_t *rec
) {
    memset(out, 0, TRI_INSTPKG_REC_SIZE);
    memcpy(out + 0,   rec->name,     UTILITY_PKG_NAME_MAX);
    memcpy(out + 128, rec->version,  UTILITY_PKG_VER_MAX);
    memcpy(out + 192, rec->arch,     UTILITY_PKG_ARCH_MAX);
    memcpy(out + 224, rec->manifest, UTILITY_PKG_FILE_MAX);
    ut_put_le64(out + 480, rec->install_time);
    ut_put_le32(out + 488, rec->file_count);
    ut_put_le32(out + 492, rec->flags);
}

static void ut_decode_installed_record(
    const unsigned char in[TRI_INSTPKG_REC_SIZE],
    utility_installed_record_t *rec
) {
    memset(rec, 0, sizeof(*rec));
    memcpy(rec->name,     in + 0,   UTILITY_PKG_NAME_MAX);
    rec->name[UTILITY_PKG_NAME_MAX - 1] = '\0';
    memcpy(rec->version,  in + 128, UTILITY_PKG_VER_MAX);
    rec->version[UTILITY_PKG_VER_MAX - 1] = '\0';
    memcpy(rec->arch,     in + 192, UTILITY_PKG_ARCH_MAX);
    rec->arch[UTILITY_PKG_ARCH_MAX - 1] = '\0';
    memcpy(rec->manifest, in + 224, UTILITY_PKG_FILE_MAX);
    rec->manifest[UTILITY_PKG_FILE_MAX - 1] = '\0';
    rec->install_time = ut_get_le64(in + 480);
    rec->file_count = ut_get_le32(in + 488);
    rec->flags = ut_get_le32(in + 492);
}

/* ============================================================================
 * Pluggable White-Hat UI Theme Engine (ZERO Viking Runes in arch-utils)
 * ========================================================================== */

void utility_ui_theme_arch_utils(utility_ui_theme_t *out_theme) {
    if (!out_theme) {
        return;
    }
    memset(out_theme, 0, sizeof(*out_theme));
    out_theme->tool_name       = "arch-utils";
    out_theme->banner_prefix   = "[arch-utils]";
    out_theme->color_primary   = "\033[1;34m"; /* Light Blue */
    out_theme->color_accent    = "\033[1;36m"; /* Cyan */
    out_theme->color_text      = "\033[1;37m"; /* Bright White */
    out_theme->color_muted     = "\033[0;37m"; /* White */
    out_theme->color_error     = "\033[1;31m"; /* Red */
    out_theme->color_reset     = "\033[0m";
    out_theme->bar_glyphs      = NULL;         /* Clean ASCII '=' fill; upper layers plug runes */
    out_theme->bar_glyph_count = 0;
    out_theme->bar_empty_glyph = "-";
    out_theme->arrow_glyph     = "->";
    out_theme->bar_width       = 20;
}

static void ui_append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    size_t len;
    if (!dst || !pos || !src || *pos + 1 >= cap) {
        return;
    }
    len = strlen(src);
    if (len > cap - *pos - 1) {
        len = cap - *pos - 1;
    }
    memcpy(dst + *pos, src, len);
    *pos += len;
    dst[*pos] = '\0';
}

void utility_ui_format_progress(
    const utility_ui_theme_t *theme,
    const char *label,
    double pct,
    int use_ansi,
    char *out_buf,
    size_t out_sz
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t;
    int width;
    int filled;
    int i;
    size_t pos = 0;
    char padded_label[32];
    char pct_buf[32];
    const char *arrow;
    const char *empty_g;

    if (!out_buf || out_sz == 0) {
        return;
    }
    out_buf[0] = '\0';

    if (!theme) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    } else {
        t = theme;
    }

    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;

    width = (t->bar_width > 0 && t->bar_width <= 60) ? t->bar_width : 20;
    filled = (int)((pct / 100.0) * (double)width + 0.0001);
    if (filled > width) filled = width;
    if (filled < 0) filled = 0;

    arrow = t->arrow_glyph ? t->arrow_glyph : "->";
    empty_g = t->bar_empty_glyph ? t->bar_empty_glyph : "-";

    {
        const char *lbl = label ? label : "sync";
        size_t llen = strlen(lbl);
        size_t k;
        if (llen > 25) llen = 25;
        memcpy(padded_label, lbl, llen);
        for (k = llen; k < 25; k++) {
            padded_label[k] = ' ';
        }
        padded_label[25] = '\0';
    }

    ui_append_str(out_buf, out_sz, &pos, "  ");
    if (use_ansi && t->color_accent) ui_append_str(out_buf, out_sz, &pos, t->color_accent);
    ui_append_str(out_buf, out_sz, &pos, arrow);
    if (use_ansi && t->color_reset) ui_append_str(out_buf, out_sz, &pos, t->color_reset);
    ui_append_str(out_buf, out_sz, &pos, " ");
    if (use_ansi && t->color_text) ui_append_str(out_buf, out_sz, &pos, t->color_text);
    ui_append_str(out_buf, out_sz, &pos, padded_label);
    if (use_ansi && t->color_reset) ui_append_str(out_buf, out_sz, &pos, t->color_reset);
    ui_append_str(out_buf, out_sz, &pos, " [");
    if (use_ansi && t->color_primary) ui_append_str(out_buf, out_sz, &pos, t->color_primary);

    for (i = 0; i < width; i++) {
        if (i < filled) {
            if (t->bar_glyphs && t->bar_glyph_count > 0) {
                const char *g = t->bar_glyphs[(size_t)i % t->bar_glyph_count];
                ui_append_str(out_buf, out_sz, &pos, g ? g : "=");
            } else {
                ui_append_str(out_buf, out_sz, &pos, "=");
            }
        } else {
            if (use_ansi && i == filled && t->color_muted) {
                ui_append_str(out_buf, out_sz, &pos, t->color_muted);
            }
            ui_append_str(out_buf, out_sz, &pos, empty_g);
        }
    }

    if (use_ansi && t->color_reset) ui_append_str(out_buf, out_sz, &pos, t->color_reset);
    sprintf(pct_buf, "] %5.1f%%", pct);
    ui_append_str(out_buf, out_sz, &pos, pct_buf);
}

int utility_ui_use_color(FILE *out) {
    const char *no_color;
    if (!out) {
        return 0;
    }
    no_color = getenv("NO_COLOR");
    if (no_color && no_color[0] != '\0') {
        return 0;
    }
    return isatty(fileno(out)) ? 1 : 0;
}

void utility_ui_print_update_start(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *distro_label,
    const char *target_label
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    int use_ansi;

    if (!out) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "%s%s%s %sStarting %s repository sync%s (%s%s%s)...\n",
            t->color_primary ? t->color_primary : "",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            t->color_reset ? t->color_reset : "",
            t->color_text ? t->color_text : "",
            distro_label ? distro_label : "package",
            t->color_reset ? t->color_reset : "",
            t->color_accent ? t->color_accent : "",
            target_label ? target_label : "amd64",
            t->color_reset ? t->color_reset : ""
        );
    } else {
        fprintf(
            out,
            "%s Starting %s repository sync (%s)...\n",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            distro_label ? distro_label : "package",
            target_label ? target_label : "amd64"
        );
    }
    fflush(out);
}

void utility_ui_print_progress_line(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *label,
    double pct,
    int done
) {
    char line[512];
    int use_ansi;

    if (!out) return;
    use_ansi = utility_ui_use_color(out);
    utility_ui_format_progress(theme, label, pct, use_ansi, line, sizeof(line));
    fprintf(out, "\r%s%s", line, done ? "\n" : "");
    fflush(out);
}

void utility_ui_print_update_complete(
    const utility_ui_theme_t *theme,
    FILE *out,
    uint32_t pkg_count,
    const char *db_path
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    int use_ansi;

    if (!out) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "%s%s%s %sUpdate complete!%s Indexed %s%lu%s packages into %s%s%s\n",
            t->color_primary ? t->color_primary : "",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            t->color_reset ? t->color_reset : "",
            t->color_text ? t->color_text : "",
            t->color_reset ? t->color_reset : "",
            t->color_accent ? t->color_accent : "",
            (unsigned long)pkg_count,
            t->color_reset ? t->color_reset : "",
            t->color_muted ? t->color_muted : "",
            db_path ? db_path : "(db)",
            t->color_reset ? t->color_reset : ""
        );
    } else {
        fprintf(
            out,
            "%s Update complete! Indexed %lu packages into %s\n",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            (unsigned long)pkg_count,
            db_path ? db_path : "(db)"
        );
    }
    fflush(out);
}

void utility_ui_print_batch_header(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *distro_label,
    const char *op_label,
    const char *root_path
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    int use_ansi;

    if (!out) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "%s%s%s %s%s %s%s (root: %s%s%s)\n",
            t->color_text ? t->color_text : "",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            t->color_reset ? t->color_reset : "",
            t->color_text ? t->color_text : "",
            distro_label ? distro_label : "pkg",
            op_label ? op_label : "batch install",
            t->color_reset ? t->color_reset : "",
            t->color_primary ? t->color_primary : "",
            root_path ? root_path : "/",
            t->color_reset ? t->color_reset : ""
        );
    } else {
        fprintf(
            out,
            "%s %s %s (root: %s)\n",
            t->banner_prefix ? t->banner_prefix : "[arch-utils]",
            distro_label ? distro_label : "pkg",
            op_label ? op_label : "batch install",
            root_path ? root_path : "/"
        );
    }
    fflush(out);
}

void utility_ui_print_batch_stage(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *stage_msg
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    const char *arrow;
    int use_ansi;

    if (!out || !stage_msg) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    arrow = t->arrow_glyph ? t->arrow_glyph : "->";
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "  %s%s%s %s%s%s\n",
            t->color_accent ? t->color_accent : "",
            arrow,
            t->color_reset ? t->color_reset : "",
            t->color_text ? t->color_text : "",
            stage_msg,
            t->color_reset ? t->color_reset : ""
        );
    } else {
        fprintf(out, "  %s %s\n", arrow, stage_msg);
    }
    fflush(out);
}

void utility_ui_print_batch_row(
    const utility_ui_theme_t *theme,
    FILE *out,
    const char *pkg_name,
    const char *cur_ver,
    const char *new_ver,
    const char *action_tag
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    const char *arrow;
    const char *cv = (cur_ver && cur_ver[0] != '\0') ? cur_ver : "(none)";
    const char *nv = (new_ver && new_ver[0] != '\0') ? new_ver : "(unknown)";
    const char *act = (action_tag && action_tag[0] != '\0') ? action_tag : "INSTALL";
    int use_ansi;

    if (!out || !pkg_name) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    arrow = t->arrow_glyph ? t->arrow_glyph : "->";
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "     %s%-18s%s %s%-16s%s %s%s%s %s%-16s%s %s[%s]%s\n",
            t->color_primary ? t->color_primary : "",
            pkg_name,
            t->color_reset ? t->color_reset : "",
            t->color_muted ? t->color_muted : "",
            cv,
            t->color_reset ? t->color_reset : "",
            t->color_accent ? t->color_accent : "",
            arrow,
            t->color_reset ? t->color_reset : "",
            t->color_primary ? t->color_primary : "",
            nv,
            t->color_reset ? t->color_reset : "",
            t->color_text ? t->color_text : "",
            act,
            t->color_reset ? t->color_reset : ""
        );
    } else {
        fprintf(out, "     %-18s %-16s %s %-16s [%s]\n", pkg_name, cv, arrow, nv, act);
    }
    fflush(out);
}

void utility_ui_print_batch_complete(
    const utility_ui_theme_t *theme,
    FILE *out,
    uint32_t installed_count,
    uint32_t err_count
) {
    utility_ui_theme_t def_theme;
    const utility_ui_theme_t *t = theme;
    int use_ansi;

    if (!out) return;
    if (!t) {
        utility_ui_theme_arch_utils(&def_theme);
        t = &def_theme;
    }
    use_ansi = utility_ui_use_color(out);
    if (use_ansi) {
        fprintf(
            out,
            "%s[%s]%s Batch complete: %s%lu%s package(s) installed (%lu errors)\n",
            (err_count == 0U) ? (t->color_accent ? t->color_accent : "")
                              : (t->color_error ? t->color_error : ""),
            (err_count == 0U) ? "OK" : "FAIL",
            t->color_reset ? t->color_reset : "",
            t->color_primary ? t->color_primary : "",
            (unsigned long)installed_count,
            t->color_reset ? t->color_reset : "",
            (unsigned long)err_count
        );
    } else {
        fprintf(
            out,
            "[%s] Batch complete: %lu package(s) installed (%lu errors)\n",
            (err_count == 0U) ? "OK" : "FAIL",
            (unsigned long)installed_count,
            (unsigned long)err_count
        );
    }
    fflush(out);
}

/* ============================================================================
 * Architecture Normalization, ELF e_machine Guard & FHS/ld Reconciler
 * ========================================================================== */

const char *utility_tri_pkg_norm_arch(const char *arch) {
    if (!arch || arch[0] == '\0') {
        return "amd64";
    }
    if (strcmp(arch, "x86_64") == 0 || strcmp(arch, "amd64") == 0) {
        return "amd64";
    }
    if (strcmp(arch, "aarch64") == 0 || strcmp(arch, "arm64") == 0) {
        return "arm64";
    }
    if (strcmp(arch, "i386") == 0 || strcmp(arch, "i686") == 0 || strcmp(arch, "x86") == 0) {
        return "i386";
    }
    if (strcmp(arch, "armv7l") == 0 || strcmp(arch, "armv7hl") == 0 || strcmp(arch, "armhf") == 0) {
        return "armhf";
    }
    if (strcmp(arch, "riscv64") == 0) {
        return "riscv64";
    }
    if (strcmp(arch, "ppc64le") == 0 || strcmp(arch, "ppc64el") == 0) {
        return "ppc64el";
    }
    if (strcmp(arch, "loongarch64") == 0 || strcmp(arch, "loong64") == 0) {
        return "loong64";
    }
    if (strcmp(arch, "noarch") == 0 || strcmp(arch, "any") == 0 || strcmp(arch, "all") == 0) {
        return "all";
    }
    return arch;
}

utility_error_t utility_tri_pkg_check_elf_arch(
    const unsigned char *header_buf,
    size_t buf_len,
    const char *expected_deb_arch
) {
    unsigned char ei_class;
    unsigned char ei_data;
    unsigned int e_machine;
    const char *norm;

    if (!header_buf || buf_len < 20) {
        return UTILITY_SUCCESS;
    }
    if (header_buf[0] != 0x7FU || header_buf[1] != 'E' ||
        header_buf[2] != 'L'  || header_buf[3] != 'F') {
        /* Not an ELF binary (text, script, config, data) */
        return UTILITY_SUCCESS;
    }

    ei_class = header_buf[4];
    ei_data  = header_buf[5];
    if (ei_class != 1U && ei_class != 2U) {
        return UTILITY_ERR_ARCH_MISMATCH;
    }

    if (ei_data == 2U) {
        e_machine = ((unsigned int)header_buf[18] << 8) | (unsigned int)header_buf[19];
    } else if (ei_data == 1U) {
        e_machine = (unsigned int)header_buf[18] | ((unsigned int)header_buf[19] << 8);
    } else {
        return UTILITY_ERR_ARCH_MISMATCH;
    }

    norm = utility_tri_pkg_norm_arch(expected_deb_arch);
    if (strcmp(norm, "amd64") == 0) {
        return (e_machine == TRI_EM_X86_64) ? UTILITY_SUCCESS : UTILITY_ERR_ARCH_MISMATCH;
    }
    if (strcmp(norm, "arm64") == 0) {
        return (e_machine == TRI_EM_AARCH64) ? UTILITY_SUCCESS : UTILITY_ERR_ARCH_MISMATCH;
    }
    if (strcmp(norm, "i386") == 0) {
        return (e_machine == TRI_EM_386) ? UTILITY_SUCCESS : UTILITY_ERR_ARCH_MISMATCH;
    }
    if (strcmp(norm, "armhf") == 0 || strcmp(norm, "armel") == 0) {
        return (e_machine == TRI_EM_ARM) ? UTILITY_SUCCESS : UTILITY_ERR_ARCH_MISMATCH;
    }
    if (strcmp(norm, "riscv64") == 0) {
        return (e_machine == TRI_EM_RISCV) ? UTILITY_SUCCESS : UTILITY_ERR_ARCH_MISMATCH;
    }
    if (strcmp(norm, "all") == 0) {
        /* Architecture: all packages must NOT contain native ELF binaries */
        return UTILITY_ERR_ARCH_MISMATCH;
    }
    return UTILITY_ERR_ARCH_MISMATCH;
}

utility_error_t utility_tri_pkg_mkdir_p(const char *dir_path, mode_t mode) {
    char tmp[UTILITY_CFG_PATH_MAX];
    size_t len;
    size_t i;

    if (!dir_path || dir_path[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    len = strlen(dir_path);
    if (len >= sizeof(tmp)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(tmp, dir_path, len + 1);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    for (i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return UTILITY_ERROR;
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return UTILITY_ERROR;
    }
    return UTILITY_SUCCESS;
}

static int tri_join2(char *dst, size_t dst_sz, const char *a, const char *b) {
    size_t alen;
    size_t blen;
    int need_slash;

    if (!dst || dst_sz == 0 || !a || !b) return -1;
    alen = strlen(a);
    while (alen > 1 && a[alen - 1] == '/') alen--;
    while (*b == '/') b++;
    blen = strlen(b);
    need_slash = (alen > 0 && a[alen - 1] != '/') ? 1 : 0;
    if (alen + (size_t)need_slash + blen + 1 > dst_sz) return -1;
    memcpy(dst, a, alen);
    if (need_slash) {
        dst[alen] = '/';
        memcpy(dst + alen + 1, b, blen + 1);
    } else {
        memcpy(dst + alen, b, blen + 1);
    }
    return 0;
}

/*
 * Pure C89 Layer 0 FHS & dynamic linker (ld-linux) symlink reconciler.
 * Ensures standard FHS directories exist and reconciles the canonical
 * dynamic loader symlink (e.g. lib64/ld-linux-x86-64.so.2 or
 * lib/ld-linux-aarch64.so.1) if a multiarch loader exists inside sysroot.
 */
utility_error_t utility_tri_pkg_reconcile_fhs_ld(
    const char *sysroot,
    const char *arch
) {
    const char *norm;
    const char *ld_dir = NULL;
    const char *ld_name = NULL;
    const char *triplet = NULL;
    char dir_buf[UTILITY_CFG_PATH_MAX];
    char ld_link_path[UTILITY_CFG_PATH_MAX];
    char cand1[UTILITY_CFG_PATH_MAX];
    char cand2[UTILITY_CFG_PATH_MAX];
    char rel_target[UTILITY_CFG_PATH_MAX];
    struct stat st;
    struct stat lst;

    if (!sysroot || sysroot[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }

    norm = utility_tri_pkg_norm_arch(arch);
    if (strcmp(norm, "amd64") == 0) {
        ld_dir  = "lib64";
        ld_name = "ld-linux-x86-64.so.2";
        triplet = "x86_64-linux-gnu";
    } else if (strcmp(norm, "arm64") == 0) {
        ld_dir  = "lib";
        ld_name = "ld-linux-aarch64.so.1";
        triplet = "aarch64-linux-gnu";
    } else if (strcmp(norm, "riscv64") == 0) {
        ld_dir  = "lib";
        ld_name = "ld-linux-riscv64-lp64d.so.1";
        triplet = "riscv64-linux-gnu";
    } else if (strcmp(norm, "i386") == 0) {
        ld_dir  = "lib";
        ld_name = "ld-linux.so.2";
        triplet = "i386-linux-gnu";
    } else if (strcmp(norm, "armhf") == 0) {
        ld_dir  = "lib";
        ld_name = "ld-linux-armhf.so.3";
        triplet = "arm-linux-gnueabihf";
    } else {
        return UTILITY_SUCCESS;
    }

    if (tri_join2(dir_buf, sizeof(dir_buf), sysroot, ld_dir) != 0 ||
        tri_join2(ld_link_path, sizeof(ld_link_path), dir_buf, ld_name) != 0) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }

    /* If canonical loader already exists and stat() resolves cleanly, nothing to repair */
    if (stat(ld_link_path, &st) == 0) {
        return UTILITY_SUCCESS;
    }

    /* Check <sysroot>/lib/<triplet>/<ld_name> then <sysroot>/usr/lib/<triplet>/<ld_name> */
    {
        char sub1[UTILITY_CFG_PATH_MAX];
        char sub2[UTILITY_CFG_PATH_MAX];
        if (tri_join2(sub1, sizeof(sub1), "lib", triplet) != 0 ||
            tri_join2(sub2, sizeof(sub2), sub1, ld_name) != 0 ||
            tri_join2(cand1, sizeof(cand1), sysroot, sub2) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        if (tri_join2(sub1, sizeof(sub1), "usr/lib", triplet) != 0 ||
            tri_join2(sub2, sizeof(sub2), sub1, ld_name) != 0 ||
            tri_join2(cand2, sizeof(cand2), sysroot, sub2) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    rel_target[0] = '\0';
    if (stat(cand1, &st) == 0) {
        if (strcmp(ld_dir, "lib64") == 0) {
            char tmp_rel[UTILITY_CFG_PATH_MAX];
            if (tri_join2(tmp_rel, sizeof(tmp_rel), "../lib", triplet) == 0) {
                (void)tri_join2(rel_target, sizeof(rel_target), tmp_rel, ld_name);
            }
        } else {
            (void)tri_join2(rel_target, sizeof(rel_target), triplet, ld_name);
        }
    } else if (stat(cand2, &st) == 0) {
        char tmp_rel[UTILITY_CFG_PATH_MAX];
        if (tri_join2(tmp_rel, sizeof(tmp_rel), "../usr/lib", triplet) == 0) {
            (void)tri_join2(rel_target, sizeof(rel_target), tmp_rel, ld_name);
        }
    }

    if (rel_target[0] != '\0') {
        if (utility_tri_pkg_mkdir_p(dir_buf, 0755) != UTILITY_SUCCESS) {
            return UTILITY_ERROR;
        }
        if (lstat(ld_link_path, &lst) == 0) {
            (void)unlink(ld_link_path);
        }
        if (symlink(rel_target, ld_link_path) != 0) {
            return UTILITY_ERROR;
        }
    }

    return UTILITY_SUCCESS;
}

/* ============================================================================
 * Binary-Neutral LE Stores: pkginfo.bin, installed_pkg.bin & mmap autocomplete
 * ========================================================================== */

static int pkg_record_cmp(const void *a, const void *b) {
    const utility_pkg_record_t *ra = (const utility_pkg_record_t *)a;
    const utility_pkg_record_t *rb = (const utility_pkg_record_t *)b;
    return strcmp(ra->name, rb->name);
}

static int installed_record_cmp(const void *a, const void *b) {
    const utility_installed_record_t *ra = (const utility_installed_record_t *)a;
    const utility_installed_record_t *rb = (const utility_installed_record_t *)b;
    return strcmp(ra->name, rb->name);
}

static utility_error_t write_autocomplete_file_from_names(
    const char *ac_path,
    const char *const *names,
    size_t count
) {
    char ac_tmp[UTILITY_CFG_PATH_MAX + 8];
    unsigned char hdr[TRI_BIN_HDR_SIZE];
    unsigned char *off_buf = NULL;
    uint32_t str_bytes = 0;
    size_t i;
    FILE *fp;

    if (!ac_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (strlen(ac_path) + 5 >= sizeof(ac_tmp)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    sprintf(ac_tmp, "%s.tmp", ac_path);

    if (count > 0) {
        off_buf = (unsigned char *)malloc(count * 4U);
        if (!off_buf) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        for (i = 0; i < count; i++) {
            ut_put_le32(off_buf + i * 4U, str_bytes);
            str_bytes += (uint32_t)(strlen(names[i]) + 1U);
        }
    }

    fp = fopen(ac_tmp, "wb");
    if (!fp) {
        free(off_buf);
        return UTILITY_ERROR;
    }

    memcpy(hdr, g_ac_magic, 4);
    ut_put_le32(hdr + 4, 1U);
    ut_put_le32(hdr + 8, (uint32_t)count);
    ut_put_le32(hdr + 12, str_bytes);

    if (fwrite(hdr, 1, TRI_BIN_HDR_SIZE, fp) != TRI_BIN_HDR_SIZE) {
        fclose(fp);
        free(off_buf);
        unlink(ac_tmp);
        return UTILITY_ERROR;
    }
    if (count > 0 && fwrite(off_buf, 1, count * 4U, fp) != count * 4U) {
        fclose(fp);
        free(off_buf);
        unlink(ac_tmp);
        return UTILITY_ERROR;
    }
    for (i = 0; i < count; i++) {
        size_t nlen = strlen(names[i]) + 1U;
        if (fwrite(names[i], 1, nlen, fp) != nlen) {
            fclose(fp);
            free(off_buf);
            unlink(ac_tmp);
            return UTILITY_ERROR;
        }
    }
    free(off_buf);
    if (fclose(fp) != 0) {
        unlink(ac_tmp);
        return UTILITY_ERROR;
    }
    if (rename(ac_tmp, ac_path) != 0) {
        unlink(ac_tmp);
        return UTILITY_ERROR;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_write_binary_stores(
    const utility_repo_paths_t *paths,
    utility_pkg_record_t *records,
    size_t count
) {
    char pi_tmp[UTILITY_CFG_PATH_MAX + 8];
    unsigned char hdr[TRI_BIN_HDR_SIZE];
    unsigned char rec_buf[TRI_PKGINFO_REC_SIZE];
    const char **name_ptrs = NULL;
    FILE *fp;
    size_t i;
    utility_error_t rc;

    if (!paths) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (count > 0 && !records) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_pkg_mkdir_p(paths->base_dir, 0755);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    (void)utility_tri_pkg_mkdir_p(paths->installed_dir, 0755);
    (void)utility_tri_pkg_mkdir_p(paths->cache_dir, 0755);

    if (count > 1) {
        qsort(records, count, sizeof(utility_pkg_record_t), pkg_record_cmp);
    }

    /* 1. Write pkginfo.bin atomically in canonical LE format */
    if (strlen(paths->pkginfo_bin) + 5 >= sizeof(pi_tmp)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    sprintf(pi_tmp, "%s.tmp", paths->pkginfo_bin);

    fp = fopen(pi_tmp, "wb");
    if (!fp) {
        return UTILITY_ERROR;
    }
    memcpy(hdr, g_pkginfo_magic, 4);
    ut_put_le32(hdr + 4, 1U);
    ut_put_le32(hdr + 8, (uint32_t)count);
    ut_put_le32(hdr + 12, TRI_PKGINFO_REC_SIZE);

    if (fwrite(hdr, 1, TRI_BIN_HDR_SIZE, fp) != TRI_BIN_HDR_SIZE) {
        fclose(fp);
        unlink(pi_tmp);
        return UTILITY_ERROR;
    }
    for (i = 0; i < count; i++) {
        ut_encode_pkg_record(rec_buf, &records[i]);
        if (fwrite(rec_buf, 1, TRI_PKGINFO_REC_SIZE, fp) != TRI_PKGINFO_REC_SIZE) {
            fclose(fp);
            unlink(pi_tmp);
            return UTILITY_ERROR;
        }
    }
    if (fclose(fp) != 0) {
        unlink(pi_tmp);
        return UTILITY_ERROR;
    }
    if (rename(pi_tmp, paths->pkginfo_bin) != 0) {
        unlink(pi_tmp);
        return UTILITY_ERROR;
    }

    /* 2. Write autocomplete.bin atomically in canonical LE format */
    if (count > 0) {
        name_ptrs = (const char **)malloc(count * sizeof(const char *));
        if (!name_ptrs) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        for (i = 0; i < count; i++) {
            name_ptrs[i] = records[i].name;
        }
    }
    rc = write_autocomplete_file_from_names(paths->autocomplete_bin, name_ptrs, count);
    free((void *)name_ptrs);
    return rc;
}

static utility_error_t load_installed_records(
    const char *path,
    utility_installed_record_t **out_recs,
    size_t *out_count
) {
    int fd;
    struct stat st;
    void *mapped;
    const unsigned char *base;
    uint32_t version;
    uint32_t count;
    uint32_t rec_size;
    uint64_t expected_sz;
    utility_installed_record_t *recs = NULL;
    size_t i;

    *out_recs = NULL;
    *out_count = 0;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) {
            return UTILITY_SUCCESS;
        }
        return UTILITY_ERROR;
    }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)TRI_BIN_HDR_SIZE) {
        close(fd);
        return UTILITY_ERR_PROTOCOL;
    }
    mapped = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) {
        return UTILITY_ERROR;
    }
    base = (const unsigned char *)mapped;
    version  = ut_get_le32(base + 4);
    count    = ut_get_le32(base + 8);
    rec_size = ut_get_le32(base + 12);

    if (memcmp(base, g_installed_magic, 4) != 0 ||
        version != 1U ||
        rec_size != TRI_INSTPKG_REC_SIZE ||
        count > 500000U) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_PROTOCOL;
    }
    expected_sz = (uint64_t)TRI_BIN_HDR_SIZE + (uint64_t)count * (uint64_t)TRI_INSTPKG_REC_SIZE;
    if (expected_sz > (uint64_t)st.st_size) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_TRUNCATED;
    }

    if (count > 0) {
        recs = (utility_installed_record_t *)malloc((size_t)count * sizeof(utility_installed_record_t));
        if (!recs) {
            munmap(mapped, (size_t)st.st_size);
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        for (i = 0; i < (size_t)count; i++) {
            ut_decode_installed_record(base + TRI_BIN_HDR_SIZE + i * TRI_INSTPKG_REC_SIZE, &recs[i]);
        }
    }
    munmap(mapped, (size_t)st.st_size);
    *out_recs = recs;
    *out_count = (size_t)count;
    return UTILITY_SUCCESS;
}

static utility_error_t write_installed_stores(
    const utility_repo_paths_t *paths,
    utility_installed_record_t *recs,
    size_t count
) {
    char ip_tmp[UTILITY_CFG_PATH_MAX + 8];
    unsigned char hdr[TRI_BIN_HDR_SIZE];
    unsigned char rec_buf[TRI_INSTPKG_REC_SIZE];
    const char **name_ptrs = NULL;
    FILE *fp;
    size_t i;
    utility_error_t rc;

    if (!paths) return UTILITY_ERROR_NULL_POINTER;
    rc = utility_tri_pkg_mkdir_p(paths->base_dir, 0755);
    if (rc != UTILITY_SUCCESS) return rc;

    if (count > 1) {
        qsort(recs, count, sizeof(utility_installed_record_t), installed_record_cmp);
    }

    if (strlen(paths->installed_pkg_bin) + 5 >= sizeof(ip_tmp)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    sprintf(ip_tmp, "%s.tmp", paths->installed_pkg_bin);

    fp = fopen(ip_tmp, "wb");
    if (!fp) {
        return UTILITY_ERROR;
    }
    memcpy(hdr, g_installed_magic, 4);
    ut_put_le32(hdr + 4, 1U);
    ut_put_le32(hdr + 8, (uint32_t)count);
    ut_put_le32(hdr + 12, TRI_INSTPKG_REC_SIZE);

    if (fwrite(hdr, 1, TRI_BIN_HDR_SIZE, fp) != TRI_BIN_HDR_SIZE) {
        fclose(fp);
        unlink(ip_tmp);
        return UTILITY_ERROR;
    }
    for (i = 0; i < count; i++) {
        ut_encode_installed_record(rec_buf, &recs[i]);
        if (fwrite(rec_buf, 1, TRI_INSTPKG_REC_SIZE, fp) != TRI_INSTPKG_REC_SIZE) {
            fclose(fp);
            unlink(ip_tmp);
            return UTILITY_ERROR;
        }
    }
    if (fclose(fp) != 0) {
        unlink(ip_tmp);
        return UTILITY_ERROR;
    }
    if (rename(ip_tmp, paths->installed_pkg_bin) != 0) {
        unlink(ip_tmp);
        return UTILITY_ERROR;
    }

    if (count > 0) {
        name_ptrs = (const char **)malloc(count * sizeof(const char *));
        if (!name_ptrs) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        for (i = 0; i < count; i++) {
            name_ptrs[i] = recs[i].name;
        }
    }
    rc = write_autocomplete_file_from_names(paths->installed_autocomplete_bin, name_ptrs, count);
    free((void *)name_ptrs);
    return rc;
}

utility_error_t utility_tri_pkg_record_installed(
    const utility_repo_paths_t *paths,
    const utility_installed_record_t *record
) {
    utility_installed_record_t *recs = NULL;
    size_t count = 0;
    size_t i;
    int replaced = 0;
    utility_error_t rc;

    if (!paths || !record || record->name[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = load_installed_records(paths->installed_pkg_bin, &recs, &count);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    for (i = 0; i < count; i++) {
        if (strcmp(recs[i].name, record->name) == 0) {
            recs[i] = *record;
            replaced = 1;
            break;
        }
    }
    if (!replaced) {
        utility_installed_record_t *nr = (utility_installed_record_t *)realloc(
            recs, (count + 1U) * sizeof(utility_installed_record_t)
        );
        if (!nr) {
            free(recs);
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        recs = nr;
        recs[count++] = *record;
    }
    rc = write_installed_stores(paths, recs, count);
    free(recs);
    return rc;
}

utility_error_t utility_tri_pkg_record_installed_batch(
    const utility_repo_paths_t *paths,
    const utility_installed_record_t *records,
    size_t count
) {
    utility_installed_record_t *exist = NULL;
    size_t exist_count = 0;
    utility_installed_record_t *incoming = NULL;
    utility_installed_record_t *merged = NULL;
    size_t i = 0;
    size_t j = 0;
    size_t m = 0;
    utility_error_t rc;

    if (!paths) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (count > 0 && !records) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = load_installed_records(paths->installed_pkg_bin, &exist, &exist_count);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (exist_count > 1U) {
        qsort(exist, exist_count, sizeof(utility_installed_record_t), installed_record_cmp);
    }

    if (count > 0U) {
        size_t uniq = 0;
        size_t k;
        incoming = (utility_installed_record_t *)malloc(count * sizeof(utility_installed_record_t));
        if (!incoming) {
            free(exist);
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        memcpy(incoming, records, count * sizeof(utility_installed_record_t));
        if (count > 1U) {
            qsort(incoming, count, sizeof(utility_installed_record_t), installed_record_cmp);
        }
        /* Deduplicate incoming by package name (keep last entry) */
        for (k = 0; k < count; k++) {
            if (incoming[k].name[0] == '\0') continue;
            if (uniq > 0U && strcmp(incoming[uniq - 1U].name, incoming[k].name) == 0) {
                incoming[uniq - 1U] = incoming[k];
            } else {
                if (uniq != k) {
                    incoming[uniq] = incoming[k];
                }
                uniq++;
            }
        }
        count = uniq;
    }

    if (exist_count + count > 0U) {
        merged = (utility_installed_record_t *)malloc(
            (exist_count + count) * sizeof(utility_installed_record_t)
        );
        if (!merged) {
            free(exist);
            free(incoming);
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        /* Two-pointer sorted merge: incoming overrides existing on equal name */
        while (i < exist_count && j < count) {
            int cmp = strcmp(exist[i].name, incoming[j].name);
            if (cmp < 0) {
                merged[m++] = exist[i++];
            } else if (cmp > 0) {
                merged[m++] = incoming[j++];
            } else {
                merged[m++] = incoming[j++];
                i++;
            }
        }
        while (i < exist_count) {
            merged[m++] = exist[i++];
        }
        while (j < count) {
            merged[m++] = incoming[j++];
        }
    }

    rc = write_installed_stores(paths, merged, m);
    free(exist);
    free(incoming);
    free(merged);
    return rc;
}

utility_error_t utility_tri_pkg_remove_installed(
    const utility_repo_paths_t *paths,
    const char *pkg_name
) {
    utility_installed_record_t *recs = NULL;
    size_t count = 0;
    size_t i;
    size_t out_n = 0;
    utility_error_t rc;

    if (!paths || !pkg_name || pkg_name[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = load_installed_records(paths->installed_pkg_bin, &recs, &count);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    for (i = 0; i < count; i++) {
        if (strcmp(recs[i].name, pkg_name) != 0) {
            if (out_n != i) {
                recs[out_n] = recs[i];
            }
            out_n++;
        }
    }
    rc = write_installed_stores(paths, recs, out_n);
    free(recs);
    return rc;
}

/* Zero-copy mmap O(log N) binary search over pkginfo.bin */
utility_error_t utility_pkginfo_lookup(
    const char *pkginfo_bin_path,
    const char *pkg_name,
    utility_pkg_record_t *out_record
) {
    int fd;
    struct stat st;
    void *mapped;
    const unsigned char *base;
    uint32_t version;
    uint32_t count;
    uint32_t rec_size;
    uint64_t expected_sz;
    uint32_t lo;
    uint32_t hi;

    if (!pkginfo_bin_path || !pkg_name || !out_record) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(pkginfo_bin_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)TRI_BIN_HDR_SIZE) {
        close(fd);
        return UTILITY_ERR_PROTOCOL;
    }
    mapped = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) {
        return UTILITY_ERROR;
    }

    base = (const unsigned char *)mapped;
    version  = ut_get_le32(base + 4);
    count    = ut_get_le32(base + 8);
    rec_size = ut_get_le32(base + 12);

    if (memcmp(base, g_pkginfo_magic, 4) != 0 ||
        version != 1U ||
        rec_size != TRI_PKGINFO_REC_SIZE) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_PROTOCOL;
    }
    expected_sz = (uint64_t)TRI_BIN_HDR_SIZE + (uint64_t)count * (uint64_t)TRI_PKGINFO_REC_SIZE;
    if (expected_sz > (uint64_t)st.st_size) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_TRUNCATED;
    }
    if (count == 0) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERROR;
    }

    lo = 0;
    hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        const unsigned char *rec_ptr = base + TRI_BIN_HDR_SIZE + (size_t)mid * TRI_PKGINFO_REC_SIZE;
        int cmp = strncmp((const char *)rec_ptr, pkg_name, UTILITY_PKG_NAME_MAX);
        if (cmp == 0) {
            ut_decode_pkg_record(rec_ptr, out_record);
            munmap(mapped, (size_t)st.st_size);
            return UTILITY_SUCCESS;
        }
        if (cmp < 0) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }

    munmap(mapped, (size_t)st.st_size);
    return UTILITY_ERROR;
}

/* Zero-copy mmap O(log N) binary search over installed_pkg.bin */
utility_error_t utility_installed_pkg_lookup(
    const char *installed_pkg_bin_path,
    const char *pkg_name,
    utility_installed_record_t *out_record
) {
    int fd;
    struct stat st;
    void *mapped;
    const unsigned char *base;
    uint32_t version;
    uint32_t count;
    uint32_t rec_size;
    uint64_t expected_sz;
    uint32_t lo;
    uint32_t hi;

    if (!installed_pkg_bin_path || !pkg_name || !out_record) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(installed_pkg_bin_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)TRI_BIN_HDR_SIZE) {
        close(fd);
        return UTILITY_ERR_PROTOCOL;
    }
    mapped = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) {
        return UTILITY_ERROR;
    }

    base = (const unsigned char *)mapped;
    version  = ut_get_le32(base + 4);
    count    = ut_get_le32(base + 8);
    rec_size = ut_get_le32(base + 12);

    if (memcmp(base, g_installed_magic, 4) != 0 ||
        version != 1U ||
        rec_size != TRI_INSTPKG_REC_SIZE) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_PROTOCOL;
    }
    expected_sz = (uint64_t)TRI_BIN_HDR_SIZE + (uint64_t)count * (uint64_t)TRI_INSTPKG_REC_SIZE;
    if (expected_sz > (uint64_t)st.st_size) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_TRUNCATED;
    }
    if (count == 0) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERROR;
    }

    lo = 0;
    hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        const unsigned char *rec_ptr = base + TRI_BIN_HDR_SIZE + (size_t)mid * TRI_INSTPKG_REC_SIZE;
        int cmp = strncmp((const char *)rec_ptr, pkg_name, UTILITY_PKG_NAME_MAX);
        if (cmp == 0) {
            ut_decode_installed_record(rec_ptr, out_record);
            munmap(mapped, (size_t)st.st_size);
            return UTILITY_SUCCESS;
        }
        if (cmp < 0) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }

    munmap(mapped, (size_t)st.st_size);
    return UTILITY_ERROR;
}

/* Zero-copy mmap O(log N) prefix search over autocomplete.bin / installed_autocomplete.bin */
utility_error_t utility_ac_query(
    const char *autocomplete_bin_path,
    const char *prefix,
    size_t max_results,
    utility_ac_match_fn cb,
    void *ctx,
    size_t *out_match_count
) {
    int fd;
    struct stat st;
    void *mapped;
    const unsigned char *base;
    const unsigned char *off_table;
    const char *strtab;
    uint32_t version;
    uint32_t name_count;
    uint32_t string_bytes;
    uint64_t offsets_bytes;
    uint64_t total_expected;
    size_t plen;
    uint32_t lo;
    uint32_t hi;
    size_t found = 0;

    if (out_match_count) {
        *out_match_count = 0;
    }
    if (!autocomplete_bin_path || !prefix || !cb) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(autocomplete_bin_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)TRI_BIN_HDR_SIZE) {
        close(fd);
        return UTILITY_ERR_PROTOCOL;
    }
    mapped = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) {
        return UTILITY_ERROR;
    }

    base = (const unsigned char *)mapped;
    version      = ut_get_le32(base + 4);
    name_count   = ut_get_le32(base + 8);
    string_bytes = ut_get_le32(base + 12);

    if (memcmp(base, g_ac_magic, 4) != 0 || version != 1U) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_PROTOCOL;
    }
    if (name_count == 0 || string_bytes == 0) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_SUCCESS;
    }
    if (name_count > 1000000U || string_bytes > 64U * 1024U * 1024U) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERROR_SIZE_LIMIT;
    }
    offsets_bytes = (uint64_t)name_count * 4U;
    total_expected = (uint64_t)TRI_BIN_HDR_SIZE + offsets_bytes + (uint64_t)string_bytes;
    if (total_expected > (uint64_t)st.st_size) {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_TRUNCATED;
    }

    off_table = base + TRI_BIN_HDR_SIZE;
    strtab = (const char *)(base + TRI_BIN_HDR_SIZE + (size_t)offsets_bytes);

    /* Ensure the string table ends with a NUL byte before reading */
    if (strtab[string_bytes - 1U] != '\0') {
        munmap(mapped, (size_t)st.st_size);
        return UTILITY_ERR_PROTOCOL;
    }

    /* Lower-bound binary search for first name >= prefix */
    plen = strlen(prefix);
    lo = 0;
    hi = name_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        uint32_t off = ut_get_le32(off_table + (size_t)mid * 4U);
        const char *name = (off < string_bytes) ? (strtab + off) : "";
        if (strcmp(name, prefix) < 0) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }

    while (lo < name_count && (max_results == 0 || found < max_results)) {
        uint32_t off = ut_get_le32(off_table + (size_t)lo * 4U);
        const char *name = (off < string_bytes) ? (strtab + off) : "";
        if (plen > 0 && strncmp(name, prefix, plen) != 0) {
            break;
        }
        found++;
        if (cb(name, ctx) != 0) {
            break;
        }
        lo++;
    }

    munmap(mapped, (size_t)st.st_size);
    if (out_match_count) {
        *out_match_count = found;
    }
    return UTILITY_SUCCESS;
}

typedef struct {
    char (*out_names)[UTILITY_PKG_NAME_MAX];
    size_t max_matches;
    size_t count;
} ac_copy_ctx_t;

static int ac_copy_cb(const char *name, void *ctx) {
    ac_copy_ctx_t *c = (ac_copy_ctx_t *)ctx;
    size_t n;
    if (c->count >= c->max_matches) {
        return 1;
    }
    n = strlen(name);
    if (n >= UTILITY_PKG_NAME_MAX) {
        n = UTILITY_PKG_NAME_MAX - 1;
    }
    memcpy(c->out_names[c->count], name, n);
    c->out_names[c->count][n] = '\0';
    c->count++;
    return 0;
}

utility_error_t utility_autocomplete_prefix(
    const char *autocomplete_bin_path,
    const char *prefix,
    char (*out_names)[UTILITY_PKG_NAME_MAX],
    size_t max_matches,
    size_t *out_match_count
) {
    ac_copy_ctx_t cctx;
    utility_error_t rc;

    if (out_match_count) {
        *out_match_count = 0;
    }
    if (!autocomplete_bin_path || !prefix || !out_names || max_matches == 0) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    cctx.out_names = out_names;
    cctx.max_matches = max_matches;
    cctx.count = 0;
    rc = utility_ac_query(autocomplete_bin_path, prefix, max_matches, ac_copy_cb, &cctx, NULL);
    if (out_match_count) {
        *out_match_count = cctx.count;
    }
    return rc;
}

/* ============================================================================
 * Uniform Tri-Distro Dispatchers
 * ========================================================================== */

int utility_tri_vercmp(
    utility_distro_id_t distro,
    const char *v1,
    const char *v2
) {
    switch (distro) {
        case UTILITY_DISTRO_FEDORA:
            return utility_tri_pkg_rpm_vercmp(v1, v2);
        case UTILITY_DISTRO_ARCH:
            return utility_tri_pkg_alpm_vercmp(v1, v2);
        case UTILITY_DISTRO_DEBIAN:
        default:
            return utility_tri_pkg_deb_vercmp(v1, v2);
    }
}

const utility_tri_repo_ops_t *utility_tri_pkg_get_ops(utility_distro_id_t distro) {
    switch (distro) {
        case UTILITY_DISTRO_DEBIAN:
            return &g_utility_tri_deb_ops;
        case UTILITY_DISTRO_FEDORA:
            return &g_utility_tri_rpm_ops;
        case UTILITY_DISTRO_ARCH:
            return &g_utility_tri_alpm_ops;
        default:
            return NULL;
    }
}

utility_error_t utility_tri_pkg_sync_index(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    utility_progress_fn progress_cb,
    void *progress_ctx,
    uint32_t *out_pkg_count
) {
    const utility_tri_repo_ops_t *ops = utility_tri_pkg_get_ops(distro);
    if (!ops || !ops->sync_index) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    return ops->sync_index(cfg, progress_cb, progress_ctx, out_pkg_count);
}

utility_error_t utility_tri_pkg_sync_host(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    uint32_t *out_pkg_count
) {
    const utility_tri_repo_ops_t *ops = utility_tri_pkg_get_ops(distro);
    if (!ops || !ops->sync_host) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    return ops->sync_host(cfg, out_pkg_count);
}

utility_error_t utility_tri_pkg_install_primitive(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    const char *pkg_path,
    const char *expected_sha256,
    const char *expected_arch
) {
    const utility_tri_repo_ops_t *ops = utility_tri_pkg_get_ops(distro);
    if (!ops || !ops->install_primitive) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    return ops->install_primitive(cfg, pkg_path, expected_sha256, expected_arch);
}

utility_error_t utility_tri_pkg_remove_primitive(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t distro,
    const char *pkg_name
) {
    const utility_tri_repo_ops_t *ops = utility_tri_pkg_get_ops(distro);
    if (!ops || !ops->remove_primitive) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }
    return ops->remove_primitive(cfg, pkg_name);
}

/* --- Preserved Public API --- */

utility_pkg_format_t utility_tri_pkg_probe(const char *filepath) {
    if (!filepath) return UTILITY_PKG_FORMAT_UNKNOWN;

    if (strstr(filepath, ".deb")) return UTILITY_PKG_FORMAT_DEB;
    if (strstr(filepath, ".pkg.tar.zst") || strstr(filepath, ".pkg.tar.xz")) return UTILITY_PKG_FORMAT_ALPM;
    if (strstr(filepath, ".rpm")) return UTILITY_PKG_FORMAT_RPM;

    return UTILITY_PKG_FORMAT_UNKNOWN;
}

utility_error_t utility_tri_pkg_inspect(const char *filepath) {
    utility_pkg_format_t fmt = utility_tri_pkg_probe(filepath);
    switch (fmt) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_inspect(filepath);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_inspect(filepath);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_inspect(filepath);
        default: return UTILITY_ERROR_INVALID_INPUT;
    }
}

utility_error_t utility_tri_pkg_extract(const char *filepath, const char *dest_dir) {
    utility_pkg_format_t fmt = utility_tri_pkg_probe(filepath);
    switch (fmt) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_extract(filepath, dest_dir);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_extract(filepath, dest_dir);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_extract(filepath, dest_dir);
        default: return UTILITY_ERROR_INVALID_INPUT;
    }
}

utility_error_t utility_tri_pkg_pack(const char *source_dir, const char *dest_file, utility_pkg_format_t format) {
    (void)source_dir;
    (void)dest_file;
    (void)format;
    return UTILITY_ERR_NOT_IMPLEMENTED;
}

int utility_tri_pkg_vercmp(const char *v1, const char *v2, utility_pkg_format_t format) {
    switch (format) {
        case UTILITY_PKG_FORMAT_DEB:  return utility_tri_pkg_deb_vercmp(v1, v2);
        case UTILITY_PKG_FORMAT_ALPM: return utility_tri_pkg_alpm_vercmp(v1, v2);
        case UTILITY_PKG_FORMAT_RPM:  return utility_tri_pkg_rpm_vercmp(v1, v2);
        default: return utility_tri_pkg_deb_vercmp(v1, v2);
    }
}

utility_error_t utility_tri_pkg_sink(const char *dest_dir, const char *file_path, const void *data, size_t size) {
    char full_path[UTILITY_CFG_PATH_MAX];
    size_t dlen;
    size_t flen;
    FILE *f;

    if (!dest_dir || !file_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (strstr(file_path, "..") != NULL || file_path[0] == '/') {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    dlen = strlen(dest_dir);
    flen = strlen(file_path);
    if (dlen + 1 + flen >= sizeof(full_path)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(full_path, dest_dir, dlen);
    full_path[dlen] = '/';
    memcpy(full_path + dlen + 1, file_path, flen + 1);

    f = fopen(full_path, "wb");
    if (!f) {
        return UTILITY_ERROR;
    }
    if (size > 0 && data) {
        if (fwrite(data, 1, size, f) != size) {
            fclose(f);
            return UTILITY_ERROR;
        }
    }
    fclose(f);
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * Unified Context-Aware Dropdown Shell Completion Engine (Layer 0 Master)
 * Shared by arch-utils (deb-pkg, rpm-pkg, arch-pkg), util_dvf, runepkg,
 * pacfiend, crackpkg, and omnivault / omniash.
 * ========================================================================== */

static const char *const g_tri_target_specs[] = {
    "amd64:x86_64-linux-gnu",
    "arm64:aarch64-linux-gnu",
    "riscv64:riscv64-linux-gnu",
    "i386:i386-linux-gnu",
    "armhf:arm-linux-gnueabihf",
    "armel:arm-linux-gnueabi",
    "ppc64el:powerpc64le-linux-gnu",
    "s390x:s390x-linux-gnu",
    "loong64:loongarch64-linux-gnu",
    "mips64el:mips64el-linux-gnuabi64",
    "mipsel:mipsel-linux-gnu",
    "sparc64:sparc64-linux-gnu",
    "hppa:hppa-linux-gnu",
    "m68k:m68k-linux-gnu",
    "alpha:alpha-linux-gnu",
    "sh4:sh4-linux-gnu",
    "powerpc:powerpc-linux-gnu",
    "ppc64:powerpc64-linux-gnu",
    "x32:x86_64-linux-gnux32",
    NULL
};

static const char *const g_tri_top_tokens[] = {
    "deb-pkg", "rpm-pkg", "arch-pkg", "deb", "rpm", "arch",
    "ar", "tar", "gzip", "xz", "zstd",
    "mkdir", "rm", "cp", "ln", "chmod", "chown", "touch",
    "md5sum", "sha256sum", "readlink",
    "--config=", "--root=", "--sysroot=", "--target=", "--allow-live-root",
    "--completion-script", "--help",
    NULL
};

static const char *const g_tri_pkg_flags[] = {
    "--sync", "--update", "--install", "--uninstall", "--remove",
    "--search", "--info", "--show", "--download", "--extract", "--status",
    "sync", "update", "install", "uninstall", "remove",
    "search", "info", "show", "download", "extract", "status",
    "--target=", "--root=", "--sysroot=",
    "--config=", "--mirror=", "--allow-live-root", "--help",
    NULL
};

static const char *const g_dvf_subcmds[] = {
    "update", "install", "remove", "uninstall", "search", "sync", "list",
    "info", "show", "status",
    "--print-config", "--print-config-file",
    "--target=", "--root=", "--sysroot=", "--config=", "--mirror=",
    "--allow-live-root", "--help",
    NULL
};

static const char *const g_runepkg_subcmds[] = {
    "update", "install", "remove", "uninstall", "purge", "upgrade",
    "search", "list", "info", "show", "status", "verify", "transactions",
    "download", "download-only", "download-depends", "download-build-depends",
    "depends", "build-depends", "cross-depends",
    "--install", "--remove", "--uninstall", "--purge", "--search",
    "--info", "--show", "--status", "--print-config", "--print-config-file",
    "--target=", "--root=", "--sysroot=", "--config=", "--allow-live-root",
    "--help",
    NULL
};

static const char *const g_pacfiend_subcmds[] = {
    "--sync", "--update", "--sync-host", "--install", "--uninstall", "--remove",
    "--purge", "--search", "--info", "--show", "--status", "--extract",
    "--print-config", "--print-config-file",
    "--target=", "--root=", "--sysroot=", "--config=", "--mirror=", "--repo=",
    "--allow-live-root", "--dry-run", "--help",
    "sync", "update", "install", "remove", "uninstall", "purge",
    "search", "info", "show", "status", "extract",
    NULL
};

static const char *const g_crackpkg_subcmds[] = {
    "--build", "--pack-dir", "--pack-dir=", "--pkgbuild=",
    "--out-dir=", "--work-dir=", "--format=", "--target=",
    "--pkgname=", "--pkgver=", "--pkgrel=", "--arch=",
    "--printsrcinfo", "--skipchecksums", "--nocheck", "--clean",
    "-i", "--install", "--root=", "--sysroot=", "--config=",
    "--allow-live-root",
    "-v", "--verbose", "-h", "--help",
    NULL
};

static const char *const g_crackpkg_formats[] = {
    "zst", "gz", "tar", NULL
};

static const char *const g_crackpkg_arches[] = {
    "x86_64", "aarch64", "riscv64", "i686", "armv7h", "any", NULL
};

typedef struct {
    utility_ac_match_fn user_cb;
    void               *user_ctx;
    char              **seen_tokens;
    size_t              seen_count;
    size_t              emitted;
    size_t              max_results;
    int                 allow_dash_options;
} tri_ac_emit_ctx_t;

static int tri_token_already_used(const tri_ac_emit_ctx_t *ectx, const char *cand) {
    size_t i;
    if (!ectx || !cand) return 0;
    for (i = 0; i < ectx->seen_count; i++) {
        if (ectx->seen_tokens[i] && strcmp(ectx->seen_tokens[i], cand) == 0) {
            return 1;
        }
    }
    return 0;
}

static int tri_emit_candidate(tri_ac_emit_ctx_t *ectx, const char *cand, int dedupe) {
    int stop;
    if (!ectx || !cand || !ectx->user_cb) return 1;
    if (ectx->emitted >= ectx->max_results) return 1;
    if (dedupe && tri_token_already_used(ectx, cand)) {
        return 0;
    }
    stop = ectx->user_cb(cand, ectx->user_ctx);
    ectx->emitted++;
    if (stop != 0 || ectx->emitted >= ectx->max_results) {
        return 1;
    }
    return 0;
}

static int tri_ac_dropdown_cb(const char *name, void *ctx) {
    tri_ac_emit_ctx_t *ectx = (tri_ac_emit_ctx_t *)ctx;
    return tri_emit_candidate(ectx, name, 1);
}

static void tri_emit_static_matches(
    tri_ac_emit_ctx_t *ectx,
    const char *const *list,
    const char *prefix
) {
    size_t plen = prefix ? strlen(prefix) : 0U;
    size_t i;

    for (i = 0; list && list[i] != NULL; i++) {
        if (ectx->emitted >= ectx->max_results) break;

        if (!ectx->allow_dash_options && list[i][0] == '-') {
            continue;
        }
        if (ectx->allow_dash_options && list[i][0] != '-') {
            continue;
        }

        if (plen == 0U || strncmp(list[i], prefix, plen) == 0) {
            if (tri_emit_candidate(ectx, list[i], 1) != 0) {
                break;
            }
        }
    }
}

static void tri_emit_prefixed_static_matches(
    tri_ac_emit_ctx_t *ectx,
    const char *flag_prefix,
    const char *const *list,
    const char *val_prefix
) {
    char buf[512];
    size_t vlen = val_prefix ? strlen(val_prefix) : 0U;
    size_t i;
    for (i = 0; list && list[i] != NULL; i++) {
        if (ectx->emitted >= ectx->max_results) break;
        if (vlen == 0U || strncmp(list[i], val_prefix, vlen) == 0) {
            snprintf(buf, sizeof(buf), "%s%s", flag_prefix, list[i]);
            if (tri_emit_candidate(ectx, buf, 0) != 0) {
                break;
            }
        }
    }
}

static int tri_str_cmp_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

/*
 * POSIX path completer for value flags (--root=, --sysroot=, --config=,
 * --pkgbuild=, --out-dir=, --work-dir=, --pack-dir=).
 * Expands a leading "~/" via HOME before opendir()/stat() while preserving
 * "~/" in every emitted candidate.
 */
static void tri_complete_flag_path(
    tri_ac_emit_ctx_t *ectx,
    const char *flag_prefix,
    const char *val_part,
    int dir_only
) {
    char disp_dir[1024];
    char fs_dir[1024];
    char full_fs[2048];
    char cand_buf[2048];
    const char *base_pfx;
    const char *last_slash;
    const char *home_env;
    size_t base_len;
    DIR *dp;
    struct dirent *de;
    char **collected = NULL;
    size_t col_count = 0U;
    size_t col_cap = 0U;
    size_t i;

    if (!ectx || !flag_prefix || !val_part) return;

    /* Handle bare "~" -> emit "<flag>~/" */
    if (strcmp(val_part, "~") == 0) {
        snprintf(cand_buf, sizeof(cand_buf), "%s~/", flag_prefix);
        (void)tri_emit_candidate(ectx, cand_buf, 0);
        return;
    }

    last_slash = strrchr(val_part, '/');
    if (last_slash) {
        size_t dlen = (size_t)(last_slash - val_part) + 1U;
        if (dlen >= sizeof(disp_dir)) {
            dlen = sizeof(disp_dir) - 1U;
        }
        memcpy(disp_dir, val_part, dlen);
        disp_dir[dlen] = '\0';
        base_pfx = last_slash + 1;
    } else {
        disp_dir[0] = '\0';
        base_pfx = val_part;
    }
    base_len = strlen(base_pfx);

    /* Expand leading "~/" against HOME for filesystem traversal only */
    if (disp_dir[0] == '~' && disp_dir[1] == '/') {
        home_env = getenv("HOME");
        if (!home_env || home_env[0] == '\0') {
            return;
        }
        snprintf(fs_dir, sizeof(fs_dir), "%s/%s", home_env, disp_dir + 2);
    } else if (disp_dir[0] == '\0') {
        strcpy(fs_dir, ".");
    } else {
        snprintf(fs_dir, sizeof(fs_dir), "%s", disp_dir);
    }

    dp = opendir(fs_dir);
    if (!dp) {
        return;
    }

    while ((de = readdir(dp)) != NULL) {
        const char *dname = de->d_name;
        struct stat st;
        int is_dir = 0;
        size_t flen;
        char *dup;

        if (strcmp(dname, ".") == 0 || strcmp(dname, "..") == 0) {
            continue;
        }
        if (dname[0] == '.' && base_pfx[0] != '.') {
            continue;
        }
        if (base_len > 0U && strncmp(dname, base_pfx, base_len) != 0) {
            continue;
        }

        flen = strlen(fs_dir);
        if (flen > 0U && fs_dir[flen - 1U] == '/') {
            snprintf(full_fs, sizeof(full_fs), "%s%s", fs_dir, dname);
        } else {
            snprintf(full_fs, sizeof(full_fs), "%s/%s", fs_dir, dname);
        }

        if (stat(full_fs, &st) == 0 && S_ISDIR(st.st_mode)) {
            is_dir = 1;
        }
        if (dir_only && !is_dir) {
            continue;
        }

        snprintf(cand_buf, sizeof(cand_buf), "%s%s%s%s",
                 flag_prefix, disp_dir, dname, is_dir ? "/" : "");

        if (col_count >= col_cap) {
            size_t new_cap = (col_cap == 0U) ? 32U : (col_cap * 2U);
            char **next_arr;
            if (new_cap > 512U) {
                break;
            }
            next_arr = (char **)realloc(collected, new_cap * sizeof(char *));
            if (!next_arr) {
                break;
            }
            collected = next_arr;
            col_cap = new_cap;
        }

        dup = (char *)malloc(strlen(cand_buf) + 1U);
        if (!dup) {
            break;
        }
        strcpy(dup, cand_buf);
        collected[col_count++] = dup;
    }
    closedir(dp);

    if (col_count > 1U) {
        qsort(collected, col_count, sizeof(char *), tri_str_cmp_ptr);
    }

    for (i = 0; i < col_count; i++) {
        if (tri_emit_candidate(ectx, collected[i], 0) != 0) {
            break;
        }
    }

    for (i = 0; i < col_count; i++) {
        free(collected[i]);
    }
    free(collected);
}

typedef struct {
    FILE *out;
} tri_ac_file_ctx_t;

static int tri_ac_file_emit_cb(const char *name, void *ctx) {
    tri_ac_file_ctx_t *fctx = (tri_ac_file_ctx_t *)ctx;
    if (!fctx || !fctx->out || !name) return 1;
    fprintf(fctx->out, "%s\n", name);
    return 0;
}

utility_error_t utility_tri_pkg_complete_line_cb(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t default_distro,
    utility_complete_mode_t mode,
    const char *comp_line,
    size_t comp_point,
    size_t max_results,
    utility_ac_match_fn cb,
    void *ctx
) {
    char line_copy[4096];
    char *tokens[64];
    size_t tok_count = 0;
    size_t cut_len;
    size_t i;
    int ends_with_space = 0;
    const char *cur_word = "";
    utility_tri_cfg_t eff_cfg;
    utility_repo_paths_t paths;
    utility_distro_id_t active_distro = default_distro;
    utility_complete_mode_t eff_mode = mode;
    int has_distro_tok = 0;
    int has_explicit_root = 0;
    int action_kind = 0; /* 0 = none, 1 = install/repo, 2 = uninstall/installed */
    tri_ac_emit_ctx_t ectx;
    utility_error_t rc;

    if (!cb) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (!comp_line) {
        comp_line = "";
    }
    cut_len = strlen(comp_line);
    if (comp_point < cut_len) {
        cut_len = comp_point;
    }
    if (cut_len >= sizeof(line_copy)) {
        cut_len = sizeof(line_copy) - 1U;
    }
    memcpy(line_copy, comp_line, cut_len);
    line_copy[cut_len] = '\0';

    if (cut_len > 0 && isspace((unsigned char)line_copy[cut_len - 1U])) {
        ends_with_space = 1;
    }

    /* Whitespace-only tokenizer keeping '=' and ':' intact inside every token */
    {
        char *p = line_copy;
        while (*p != '\0' && tok_count < 63U) {
            while (*p != '\0' && isspace((unsigned char)*p)) p++;
            if (*p == '\0') break;
            tokens[tok_count++] = p;
            while (*p != '\0' && !isspace((unsigned char)*p)) p++;
            if (*p != '\0') {
                *p++ = '\0';
            }
        }
    }

    if (ends_with_space) {
        cur_word = "";
    } else if (tok_count > 0) {
        cur_word = tokens[tok_count - 1U];
        tok_count--;
    }

    if (cfg) {
        eff_cfg = *cfg;
    } else {
        (void)utility_tri_cfg_load_default(&eff_cfg);
    }

    /* Auto-detect mode from argv[0] when UTILITY_COMPLETE_MODE_AUTO */
    if (eff_mode == UTILITY_COMPLETE_MODE_AUTO && tok_count > 0) {
        const char *prog = strrchr(tokens[0], '/');
        prog = prog ? (prog + 1) : tokens[0];
        if (strcmp(prog, "util_dvf") == 0 || strcmp(prog, "dvf") == 0) {
            eff_mode = UTILITY_COMPLETE_MODE_DVF;
            active_distro = UTILITY_DISTRO_FEDORA;
        } else if (strcmp(prog, "runepkg") == 0 || strcmp(prog, "runas") == 0) {
            eff_mode = UTILITY_COMPLETE_MODE_RUNEPKG;
            active_distro = UTILITY_DISTRO_DEBIAN;
        } else if (strcmp(prog, "pacfiend") == 0) {
            eff_mode = UTILITY_COMPLETE_MODE_PACFIEND;
            active_distro = UTILITY_DISTRO_ARCH;
        } else if (strcmp(prog, "crackpkg") == 0) {
            eff_mode = UTILITY_COMPLETE_MODE_CRACKPKG;
            active_distro = UTILITY_DISTRO_ARCH;
        } else {
            eff_mode = UTILITY_COMPLETE_MODE_ARCHUTILS;
            if (strcmp(prog, "deb-pkg") == 0) {
                active_distro = UTILITY_DISTRO_DEBIAN;
                has_distro_tok = 1;
            } else if (strcmp(prog, "rpm-pkg") == 0) {
                active_distro = UTILITY_DISTRO_FEDORA;
                has_distro_tok = 1;
            } else if (strcmp(prog, "arch-pkg") == 0) {
                active_distro = UTILITY_DISTRO_ARCH;
                has_distro_tok = 1;
            }
        }
    } else if (eff_mode == UTILITY_COMPLETE_MODE_ARCHUTILS && tok_count > 0) {
        const char *prog = strrchr(tokens[0], '/');
        prog = prog ? (prog + 1) : tokens[0];
        if (strcmp(prog, "deb-pkg") == 0) {
            active_distro = UTILITY_DISTRO_DEBIAN;
            has_distro_tok = 1;
        } else if (strcmp(prog, "rpm-pkg") == 0) {
            active_distro = UTILITY_DISTRO_FEDORA;
            has_distro_tok = 1;
        } else if (strcmp(prog, "arch-pkg") == 0) {
            active_distro = UTILITY_DISTRO_ARCH;
            has_distro_tok = 1;
        }
    }

    /* Scan preceding tokens for config/root/target/distro/action context */
    for (i = 1; i < tok_count; i++) {
        const char *t = tokens[i];
        if (strncmp(t, "--config=", 9) == 0 && t[9] != '\0') {
            (void)utility_tri_cfg_load_file(&eff_cfg, t + 9);
        } else if (strcmp(t, "--config") == 0 && i + 1U < tok_count) {
            (void)utility_tri_cfg_load_file(&eff_cfg, tokens[++i]);
        } else if (strncmp(t, "--root=", 7) == 0 && t[7] != '\0') {
            (void)utility_tri_cfg_set_kv(&eff_cfg, "target_root", t + 7, NULL);
            has_explicit_root = 1;
        } else if (strcmp(t, "--root") == 0 && i + 1U < tok_count) {
            (void)utility_tri_cfg_set_kv(&eff_cfg, "target_root", tokens[++i], NULL);
            has_explicit_root = 1;
        } else if (strncmp(t, "--sysroot=", 10) == 0 && t[10] != '\0') {
            (void)utility_tri_cfg_set_kv(&eff_cfg, "target_root", t + 10, NULL);
            has_explicit_root = 1;
        } else if (strcmp(t, "--sysroot") == 0 && i + 1U < tok_count) {
            (void)utility_tri_cfg_set_kv(&eff_cfg, "target_root", tokens[++i], NULL);
            has_explicit_root = 1;
        } else if (strncmp(t, "--target=", 9) == 0 && t[9] != '\0') {
            (void)utility_tri_cfg_set_target_spec(&eff_cfg, t + 9, has_explicit_root ? 0 : 1);
        } else if (strcmp(t, "--target") == 0 && i + 1U < tok_count) {
            (void)utility_tri_cfg_set_target_spec(&eff_cfg, tokens[++i], has_explicit_root ? 0 : 1);
        } else if (strcmp(t, "deb-pkg") == 0) {
            active_distro = UTILITY_DISTRO_DEBIAN;
            has_distro_tok = 1;
        } else if (strcmp(t, "rpm-pkg") == 0) {
            active_distro = UTILITY_DISTRO_FEDORA;
            has_distro_tok = 1;
        } else if (strcmp(t, "arch-pkg") == 0) {
            active_distro = UTILITY_DISTRO_ARCH;
            has_distro_tok = 1;
        } else if (strcmp(t, "--uninstall") == 0 || strcmp(t, "uninstall") == 0 ||
                   strcmp(t, "--remove") == 0 || strcmp(t, "remove") == 0 ||
                   strcmp(t, "--purge") == 0 || strcmp(t, "purge") == 0 ||
                   strcmp(t, "--status") == 0 || strcmp(t, "status") == 0 ||
                   strcmp(t, "-r") == 0 || strcmp(t, "-R") == 0) {
            action_kind = 2;
        } else if (strcmp(t, "--install") == 0 || strcmp(t, "install") == 0 ||
                   strcmp(t, "-i") == 0 || strcmp(t, "search") == 0 ||
                   strcmp(t, "--search") == 0 ||
                   strcmp(t, "info") == 0 || strcmp(t, "--info") == 0 ||
                   strcmp(t, "show") == 0 || strcmp(t, "--show") == 0 ||
                   strcmp(t, "download") == 0 || strcmp(t, "--download") == 0 ||
                   strcmp(t, "download-only") == 0 ||
                   strcmp(t, "download-depends") == 0 ||
                   strcmp(t, "download-build-depends") == 0 ||
                   strcmp(t, "depends") == 0 ||
                   strcmp(t, "build-depends") == 0 ||
                   strcmp(t, "cross-depends") == 0 ||
                   strcmp(t, "upgrade") == 0) {
            action_kind = 1;
        }
    }

    memset(&ectx, 0, sizeof(ectx));
    ectx.user_cb = cb;
    ectx.user_ctx = ctx;
    ectx.seen_tokens = (tok_count > 1) ? (tokens + 1) : NULL;
    ectx.seen_count = (tok_count > 1) ? (tok_count - 1U) : 0U;
    ectx.emitted = 0;
    ectx.max_results = (max_results > 0) ? max_results : 99U;
    {
        int user_typed_dash = 0;
        size_t orig_tok_count = tok_count;
        if (cur_word[0] == '-') {
            user_typed_dash = 1;
        } else {
            for (i = 0; i < orig_tok_count; i++) {
                if (tokens[i] && tokens[i][0] == '-') {
                    user_typed_dash = 1;
                    break;
                }
            }
        }
        ectx.allow_dash_options = user_typed_dash;
    }

    /* 1. Multi-arch --target=<arch>:<triplet> dropdown completion */
    if (strncmp(cur_word, "--target=", 9) == 0) {
        tri_emit_prefixed_static_matches(&ectx, "--target=", g_tri_target_specs, cur_word + 9);
        return UTILITY_SUCCESS;
    }

    /* 2. Value-flag POSIX path completion (with ~/ expansion preserving ~/) */
    if (strncmp(cur_word, "--root=", 7) == 0) {
        tri_complete_flag_path(&ectx, "--root=", cur_word + 7, 1);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--sysroot=", 10) == 0) {
        tri_complete_flag_path(&ectx, "--sysroot=", cur_word + 10, 1);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--config=", 9) == 0) {
        tri_complete_flag_path(&ectx, "--config=", cur_word + 9, 0);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--pkgbuild=", 11) == 0) {
        tri_complete_flag_path(&ectx, "--pkgbuild=", cur_word + 11, 0);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--out-dir=", 10) == 0) {
        tri_complete_flag_path(&ectx, "--out-dir=", cur_word + 10, 1);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--work-dir=", 11) == 0) {
        tri_complete_flag_path(&ectx, "--work-dir=", cur_word + 11, 1);
        return UTILITY_SUCCESS;
    }
    if (strncmp(cur_word, "--pack-dir=", 11) == 0) {
        tri_complete_flag_path(&ectx, "--pack-dir=", cur_word + 11, 1);
        return UTILITY_SUCCESS;
    }

    /* 3. crackpkg value-flag static enums (--format=, --arch=) */
    if (eff_mode == UTILITY_COMPLETE_MODE_CRACKPKG) {
        if (strncmp(cur_word, "--format=", 9) == 0) {
            tri_emit_prefixed_static_matches(&ectx, "--format=", g_crackpkg_formats, cur_word + 9);
            return UTILITY_SUCCESS;
        }
        if (strncmp(cur_word, "--arch=", 7) == 0) {
            tri_emit_prefixed_static_matches(&ectx, "--arch=", g_crackpkg_arches, cur_word + 7);
            return UTILITY_SUCCESS;
        }
        /* Space-separated --pack-dir <dir> */
        if (tok_count >= 2U && strcmp(tokens[tok_count - 1U], "--pack-dir") == 0 && cur_word[0] != '-') {
            tri_complete_flag_path(&ectx, "", cur_word, 1);
            return UTILITY_SUCCESS;
        }
    }

    /* 4. Space-separated --root / --sysroot / --config / --target fallback */
    if (tok_count >= 2U && cur_word[0] != '-') {
        const char *prev_tok = tokens[tok_count - 1U];
        if (strcmp(prev_tok, "--root") == 0 || strcmp(prev_tok, "--sysroot") == 0) {
            tri_complete_flag_path(&ectx, "", cur_word, 1);
            return UTILITY_SUCCESS;
        }
        if (strcmp(prev_tok, "--config") == 0) {
            tri_complete_flag_path(&ectx, "", cur_word, 0);
            return UTILITY_SUCCESS;
        }
        if (strcmp(prev_tok, "--target") == 0) {
            tri_emit_prefixed_static_matches(&ectx, "", g_tri_target_specs, cur_word);
            return UTILITY_SUCCESS;
        }
    }

    /* 5. Package-name mmap autocomplete dropdown (repo vs installed store) */
    if (eff_mode != UTILITY_COMPLETE_MODE_CRACKPKG && action_kind != 0 && cur_word[0] != '-') {
        const char *ac_file;
        rc = utility_tri_cfg_resolve_paths(&eff_cfg, active_distro, &paths);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        ac_file = (action_kind == 2) ? paths.installed_autocomplete_bin : paths.autocomplete_bin;
        (void)utility_ac_query(ac_file, cur_word, ectx.max_results * 2U, tri_ac_dropdown_cb, &ectx, NULL);
        return UTILITY_SUCCESS;
    }

    /* 6. Command / distro / flag dropdown suggestions */
    if (eff_mode == UTILITY_COMPLETE_MODE_DVF) {
        tri_emit_static_matches(&ectx, g_dvf_subcmds, cur_word);
    } else if (eff_mode == UTILITY_COMPLETE_MODE_RUNEPKG) {
        tri_emit_static_matches(&ectx, g_runepkg_subcmds, cur_word);
    } else if (eff_mode == UTILITY_COMPLETE_MODE_PACFIEND) {
        tri_emit_static_matches(&ectx, g_pacfiend_subcmds, cur_word);
    } else if (eff_mode == UTILITY_COMPLETE_MODE_CRACKPKG) {
        tri_emit_static_matches(&ectx, g_crackpkg_subcmds, cur_word);
    } else {
        if (!has_distro_tok) {
            tri_emit_static_matches(&ectx, g_tri_top_tokens, cur_word);
        } else {
            tri_emit_static_matches(&ectx, g_tri_pkg_flags, cur_word);
        }
    }

    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_complete_line(
    const utility_tri_cfg_t *cfg,
    utility_distro_id_t default_distro,
    utility_complete_mode_t mode,
    const char *comp_line,
    size_t comp_point,
    size_t max_results,
    FILE *out
) {
    tri_ac_file_ctx_t fctx;
    if (!out) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fctx.out = out;
    return utility_tri_pkg_complete_line_cb(
        cfg, default_distro, mode, comp_line, comp_point, max_results,
        tri_ac_file_emit_cb, &fctx
    );
}

static void tri_sanitize_shell_ident(const char *raw, char *out, size_t out_sz) {
    size_t i = 0;
    size_t j = 0;
    if (!out || out_sz < 2U) return;
    if (!raw || raw[0] == '\0') {
        strncpy(out, "arch_utils", out_sz - 1U);
        out[out_sz - 1U] = '\0';
        return;
    }
    /* Strip leading path if any */
    {
        const char *slash = strrchr(raw, '/');
        if (slash && slash[1] != '\0') {
            raw = slash + 1;
        }
    }
    for (i = 0; raw[i] != '\0' && j + 1U < out_sz; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (isalnum(c)) {
            out[j++] = (char)c;
        } else {
            out[j++] = '_';
        }
    }
    if (j == 0U) {
        strncpy(out, "arch_utils", out_sz - 1U);
        out[out_sz - 1U] = '\0';
        return;
    }
    out[j] = '\0';
}

void utility_tri_pkg_print_completion_script(const char *tool_name, FILE *out) {
    const char *t = (tool_name && tool_name[0] != '\0') ? tool_name : "arch-utils";
    char fn_suffix[64];
    if (!out) return;

    tri_sanitize_shell_ident(t, fn_suffix, sizeof(fn_suffix));

    fprintf(out, "# Unified Layer 0 dropdown tab-completion hook for %s (Bash / Zsh / omniash)\n", t);
    fprintf(out, "# Usage: eval \"$(%s --completion-script)\"\n", t);
    fprintf(out, "_%s_complete() {\n", fn_suffix);
    fprintf(out, "    local IFS=$'\\n'\n");
    fprintf(out, "    local cline=\"${COMP_LINE:-${COMP_WORDS[*]}}\"\n");
    fprintf(out, "    local cpoint=\"${COMP_POINT:-${#cline}}\"\n");
    fprintf(out, "    local bin=\"${COMP_WORDS[0]:-%s}\"\n", t);
    fprintf(out, "    if [ ! -x \"$bin\" ] && ! command -v \"$bin\" >/dev/null 2>&1; then\n");
    fprintf(out, "        bin=\"%s\"\n", t);
    fprintf(out, "    fi\n");
    fprintf(out, "    local out\n");
    fprintf(out, "    out=$(COMP_LINE=\"$cline\" COMP_POINT=\"$cpoint\" \"$bin\" --complete-line 2>/dev/null)\n");
    fprintf(out, "    local prefix_line=\"${cline:0:$cpoint}\"\n");
    fprintf(out, "    local raw_cur=\"\"\n");
    fprintf(out, "    if [[ -n \"$prefix_line\" && \"$prefix_line\" != *[[:space:]] ]]; then\n");
    fprintf(out, "        raw_cur=\"${prefix_line##*[[:space:]]}\"\n");
    fprintf(out, "    fi\n");
    fprintf(out, "    local wb_prefix=\"\"\n");
    fprintf(out, "    if [[ -n \"${BASH_VERSION:-}\" && -n \"$raw_cur\" ]]; then\n");
    fprintf(out, "        local wb=\"${COMP_WORDBREAKS:-}\"\n");
    fprintf(out, "        local idx=$(( ${#raw_cur} - 1 ))\n");
    fprintf(out, "        while [ \"$idx\" -ge 0 ]; do\n");
    fprintf(out, "            local ch=\"${raw_cur:$idx:1}\"\n");
    fprintf(out, "            if [[ \"$wb\" == *\"$ch\"* ]]; then\n");
    fprintf(out, "                wb_prefix=\"${raw_cur:0:$((idx + 1))}\"\n");
    fprintf(out, "                break\n");
    fprintf(out, "            fi\n");
    fprintf(out, "            idx=$(( idx - 1 ))\n");
    fprintf(out, "        done\n");
    fprintf(out, "    fi\n");
    fprintf(out, "    COMPREPLY=()\n");
    fprintf(out, "    if [ -n \"$out\" ]; then\n");
    fprintf(out, "        local line\n");
    fprintf(out, "        while IFS= read -r line; do\n");
    fprintf(out, "            [ -z \"$line\" ] && continue\n");
    fprintf(out, "            if [ -n \"$wb_prefix\" ] && [[ \"$line\" == \"$wb_prefix\"* ]]; then\n");
    fprintf(out, "                line=\"${line#\"$wb_prefix\"}\"\n");
    fprintf(out, "            fi\n");
    fprintf(out, "            COMPREPLY+=(\"$line\")\n");
    fprintf(out, "        done <<< \"$out\"\n");
    fprintf(out, "    fi\n");
    fprintf(out, "    if [ \"${#COMPREPLY[@]}\" -eq 1 ]; then\n");
    fprintf(out, "        case \"${COMPREPLY[0]}\" in\n");
    fprintf(out, "            *=|*/|*:)\n");
    fprintf(out, "                if [[ -n \"${BASH_VERSION:-}\" ]] && type compopt >/dev/null 2>&1; then\n");
    fprintf(out, "                    compopt -o nospace\n");
    fprintf(out, "                fi\n");
    fprintf(out, "                ;;\n");
    fprintf(out, "        esac\n");
    fprintf(out, "    fi\n");
    fprintf(out, "}\n");
    fprintf(out, "complete -o default -F _%s_complete %s\n", fn_suffix, t);
}

