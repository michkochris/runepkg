/******************************************************************************
- Filename:    utility_tri_pkg_rpm.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Layer 0 Priority 2 Fedora / RPM Package Backend (Pure ANSI C89):
               - Dynamic 8-byte-aligned RPM signature skip + immutable header
                 parser + tag 1125 payload magic-byte fallback (gzip/xz/zstd/raw)
               - Authentic RPM EVR version comparator (epoch, ~, ^)
               - Streaming repomd.xml & primary.xml XML scanner -> pkginfo.bin
                 + autocomplete.bin (binary-neutral LE stores)
               - 4-Gate Zero-Disk-Touch Primitive Install (Live-Root Latch ->
                 Header/Arch -> SHA-256 -> Pre-Write In-Memory CPIO Audit with
                 ELF ArchGate & nlink>1 hardlink tracking -> Jailed CPIO Commit
                 with deferred hardlink materialization -> FHS/ld -> DB)
               - LIFO Manifest Uninstall (rpm_remove_primitive)
               - Forward-compatible HTTP/1.1-2-3 style extension seams
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg_internal.h"
#include "utility_cpio.h"
#include "utility_stream.h"
#include "utility_digestion.h"
#include "utility_fluxmatter.h"
#include "utility_rawmatter.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* RPM binary magic and tag constants */
#define RPM_LEAD_MAGIC_0      0xEDU
#define RPM_LEAD_MAGIC_1      0xABU
#define RPM_LEAD_MAGIC_2      0xEEU
#define RPM_LEAD_MAGIC_3      0xDBU
#define RPM_LEAD_SIZE         96U

#define RPM_HDR_MAGIC_0       0x8EU
#define RPM_HDR_MAGIC_1       0xADU
#define RPM_HDR_MAGIC_2       0xE8U
#define RPM_HDR_MAGIC_3       0x01U

/* Signature Header tags (for Crypto / OpenPGP seam) */
#define RPMSIGTAG_DSA         267U
#define RPMSIGTAG_RSA         268U
#define RPMSIGTAG_SHA256      273U
#define RPMSIGTAG_OPENPGP     278U
#define RPMSIGTAG_PGP         1002U

/* Immutable Main Header tags */
#define RPMTAG_NAME              1000U
#define RPMTAG_VERSION           1001U
#define RPMTAG_RELEASE           1002U
#define RPMTAG_EPOCH             1003U
#define RPMTAG_ARCH              1022U
#define RPMTAG_PAYLOADFORMAT     1124U
#define RPMTAG_PAYLOADCOMPRESSOR 1125U
#define RPMTAG_PAYLOADSHA256     5092U
#define RPMTAG_PAYLOADSHA256ALT  5097U

#define RPM_TYPE_INT32        4U
#define RPM_TYPE_STRING       6U
#define RPM_TYPE_BIN          7U
#define RPM_TYPE_STRING_ARRAY 8U
#define RPM_TYPE_I18NSTRING   9U

#define RPM_MAX_INDEX_COUNT   262144U
#define RPM_MAX_STORE_SIZE    (64UL * 1024UL * 1024UL)
/* 64 KB buffer capacity for hybrid ML-DSA-87 + Ed448 OpenPGP v6 packets/certificates */
#define RPM_OPENPGP_BUF_CAP   65536U

/* Optional Layer 2 pluggable extension seams (inert in deterministic Layer 0) */
static utility_rpm_hooks_t s_rpm_hooks;
static int s_rpm_hooks_active = 0;

void utility_tri_pkg_rpm_set_hooks(const utility_rpm_hooks_t *hooks) {
    if (!hooks) {
        memset(&s_rpm_hooks, 0, sizeof(s_rpm_hooks));
        s_rpm_hooks_active = 0;
        return;
    }
    s_rpm_hooks = *hooks;
    s_rpm_hooks_active = 1;
}

/* --- Small Bounds-Checked String Helpers (Zero Format-Overflow Warnings) --- */

static void rpm_copy_field(char *dst, size_t dst_sz, const char *src) {
    size_t len;
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        src++;
    }
    len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n')) {
        len--;
    }
    if (len >= dst_sz) {
        len = dst_sz - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int rpm_append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    size_t len;
    if (!dst || !pos || !src || *pos >= cap) {
        return -1;
    }
    len = strlen(src);
    if (len > cap - *pos - 1) {
        return -1;
    }
    memcpy(dst + *pos, src, len);
    *pos += len;
    dst[*pos] = '\0';
    return 0;
}

static uint32_t rpm_get_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static int rpm_path_is_jailed(const char *path, const char *linkname) {
    size_t plen;
    if (!path) {
        return 0;
    }
    if (strcmp(path, "..") == 0 || strncmp(path, "../", 3) == 0 ||
        strstr(path, "/../") != NULL) {
        return 0;
    }
    plen = strlen(path);
    if (plen >= 3 && strcmp(path + plen - 3, "/..") == 0) {
        return 0;
    }
    if (linkname && linkname[0] != '\0') {
        size_t llen = strlen(linkname);
        if (strcmp(linkname, "..") == 0 || strncmp(linkname, "../", 3) == 0 ||
            strstr(linkname, "/../") != NULL) {
            return 0;
        }
        if (llen >= 3 && strcmp(linkname + llen - 3, "/..") == 0) {
            return 0;
        }
    }
    return 1;
}

/* ============================================================================
 * 1. Binary RPM Lead + Dynamic Signature Skip + Immutable Header Parser
 *    + Payload Magic-Byte Fallback (gzip / xz / zstd / raw CPIO)
 * ========================================================================== */

typedef struct {
    char                   name[UTILITY_PKG_NAME_MAX];
    char                   version[UTILITY_PKG_VER_MAX];
    char                   release[UTILITY_PKG_VER_MAX];
    char                   evr[UTILITY_PKG_VER_MAX];
    char                   arch[UTILITY_PKG_ARCH_MAX];
    char                   payload_format[32];
    char                   payload_compressor[32];
    uint32_t               epoch;
    int                    has_epoch;
    utility_format_t       codec_fmt;
    uint64_t               payload_offset;
    utility_rpm_sig_info_t sig_info;
} rpm_parsed_meta_t;

static int rpm_read_exact_fd(int fd, void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = read(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static utility_format_t rpm_codec_from_tag(const char *comp) {
    if (!comp || comp[0] == '\0') {
        return UTILITY_FMT_UNKNOWN;
    }
    if (strcmp(comp, "gzip") == 0 || strcmp(comp, "gz") == 0) {
        return UTILITY_FMT_GZIP;
    }
    if (strcmp(comp, "xz") == 0 || strcmp(comp, "lzma") == 0) {
        return UTILITY_FMT_XZ;
    }
    if (strcmp(comp, "zstd") == 0 || strcmp(comp, "zst") == 0) {
        return UTILITY_FMT_ZSTD;
    }
    if (strcmp(comp, "none") == 0 || strcmp(comp, "raw") == 0 ||
        strcmp(comp, "uncompressed") == 0) {
        return UTILITY_FMT_RAW;
    }
    return UTILITY_FMT_UNKNOWN;
}

static utility_format_t rpm_sniff_payload_magic(const unsigned char magic[6], size_t len) {
    if (len >= 2 && magic[0] == 0x1FU && magic[1] == 0x8BU) {
        return UTILITY_FMT_GZIP;
    }
    if (len >= 6 && magic[0] == 0xFDU && magic[1] == 0x37U && magic[2] == 0x7AU &&
        magic[3] == 0x58U && magic[4] == 0x5AU && magic[5] == 0x00U) {
        return UTILITY_FMT_XZ;
    }
    if (len >= 4 && magic[0] == 0x28U && magic[1] == 0xB5U &&
        magic[2] == 0x2FU && magic[3] == 0xFDU) {
        return UTILITY_FMT_ZSTD;
    }
    if (len >= 6 &&
        (memcmp(magic, "070701", 6) == 0 || memcmp(magic, "070702", 6) == 0)) {
        return UTILITY_FMT_RAW;
    }
    return UTILITY_FMT_UNKNOWN;
}

static int rpm_extract_store_string(
    const unsigned char *store,
    uint32_t store_size,
    uint32_t offset,
    char *dst,
    size_t dst_sz
) {
    size_t max_avail;
    size_t slen = 0;

    if (!store || !dst || dst_sz == 0 || offset >= store_size) {
        return -1;
    }
    max_avail = (size_t)(store_size - offset);
    while (slen < max_avail && store[offset + slen] != '\0') {
        slen++;
    }
    if (slen == max_avail) {
        return -1; /* Unterminated string inside header store */
    }
    if (slen >= dst_sz) {
        slen = dst_sz - 1;
    }
    memcpy(dst, store + offset, slen);
    dst[slen] = '\0';
    return 0;
}

static int rpm_normalize_sha256_hex(const char *src, char out_hex[65]) {
    size_t i;
    if (!src || !out_hex) {
        return -1;
    }
    if (strlen(src) != 64U) {
        return -1;
    }
    for (i = 0; i < 64U; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= '0' && c <= '9') {
            out_hex[i] = (char)c;
        } else if (c >= 'a' && c <= 'f') {
            out_hex[i] = (char)c;
        } else if (c >= 'A' && c <= 'F') {
            out_hex[i] = (char)(c - 'A' + 'a');
        } else {
            return -1;
        }
    }
    out_hex[64] = '\0';
    return 0;
}

static int rpm_hex_eq_ci(const char *a, const char *b) {
    size_t i;
    if (!a || !b) {
        return 0;
    }
    for (i = 0; i < 64U; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca == '\0' || cb == '\0' || ca != cb) {
            return 0;
        }
    }
    return (a[64] == '\0' && b[64] == '\0') ? 1 : 0;
}

/*
 * Inspect RPMSIGTAG_OPENPGP (Tag 278) STRING_ARRAY / STRING packets using a
 * 64 KB buffer (RPM_OPENPGP_BUF_CAP) so ~42-45 KB hybrid ML-DSA-87 + Ed448
 * OpenPGP v6 packets and certificates are accepted without truncation/overflow.
 */
static utility_error_t rpm_inspect_openpgp_v6_tag(
    const unsigned char *store,
    uint32_t store_size,
    uint32_t offset,
    uint32_t count,
    uint32_t *out_pkt_count,
    uint32_t *out_total_bytes
) {
    char *pkt_buf;
    uint32_t cur = offset;
    uint32_t k;
    uint32_t total = 0;

    if (!store || count == 0U || offset >= store_size) {
        return UTILITY_ERR_PROTOCOL;
    }
    pkt_buf = (char *)malloc((size_t)RPM_OPENPGP_BUF_CAP);
    if (!pkt_buf) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }

    for (k = 0; k < count; k++) {
        size_t avail;
        size_t slen = 0;

        if (cur >= store_size) {
            free(pkt_buf);
            return UTILITY_ERR_PROTOCOL;
        }
        avail = (size_t)(store_size - cur);
        while (slen < avail && store[cur + slen] != '\0') {
            slen++;
        }
        if (slen == avail) {
            free(pkt_buf);
            return UTILITY_ERR_PROTOCOL; /* Unterminated OpenPGP packet string */
        }
        if (slen >= (size_t)RPM_OPENPGP_BUF_CAP) {
            free(pkt_buf);
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        memcpy(pkt_buf, store + cur, slen);
        pkt_buf[slen] = '\0';
        total += (uint32_t)slen;
        cur += (uint32_t)slen + 1U;
    }

    free(pkt_buf);
    if (out_pkt_count) *out_pkt_count = count;
    if (out_total_bytes) *out_total_bytes = total;
    return UTILITY_SUCCESS;
}

static utility_error_t rpm_parse_metadata_fd(int fd, rpm_parsed_meta_t *meta) {
    unsigned char lead[RPM_LEAD_SIZE];
    unsigned char hdr_intro[16];
    uint32_t sig_nindex;
    uint32_t sig_hsize;
    uint64_t sig_idx_bytes;
    uint64_t sig_raw_body;
    uint64_t sig_aligned_body;
    uint64_t hdr_offset;
    uint32_t hdr_nindex;
    uint32_t hdr_hsize;
    uint64_t hdr_idx_bytes;
    unsigned char *buf = NULL;
    uint32_t i;
    uint32_t prev_sig_tag = 0U;
    uint32_t prev_hdr_tag = 0U;
    unsigned char payload_magic[6];
    ssize_t mread;

    if (fd < 0 || !meta) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    memset(meta, 0, sizeof(*meta));

    if (lseek(fd, 0, SEEK_SET) != 0) {
        return UTILITY_ERROR;
    }

    /* 1. Validate 96-byte RPM Lead */
    if (rpm_read_exact_fd(fd, lead, RPM_LEAD_SIZE) != 0) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (lead[0] != RPM_LEAD_MAGIC_0 || lead[1] != RPM_LEAD_MAGIC_1 ||
        lead[2] != RPM_LEAD_MAGIC_2 || lead[3] != RPM_LEAD_MAGIC_3) {
        return UTILITY_ERR_PROTOCOL;
    }

    /* 2. Read Signature Header Intro & Compute Dynamic 8-Byte-Aligned Jump */
    if (rpm_read_exact_fd(fd, hdr_intro, 16) != 0) {
        return UTILITY_ERR_PROTOCOL;
    }
    if (hdr_intro[0] != RPM_HDR_MAGIC_0 || hdr_intro[1] != RPM_HDR_MAGIC_1 ||
        hdr_intro[2] != RPM_HDR_MAGIC_2 || hdr_intro[3] != RPM_HDR_MAGIC_3) {
        return UTILITY_ERR_PROTOCOL;
    }

    sig_nindex = rpm_get_be32(hdr_intro + 8);
    sig_hsize  = rpm_get_be32(hdr_intro + 12);
    if (sig_nindex > RPM_MAX_INDEX_COUNT || (uint64_t)sig_hsize > (uint64_t)RPM_MAX_STORE_SIZE) {
        return UTILITY_ERR_PROTOCOL;
    }

    /*
     * Guardrail #1: Dynamic signature header skip with overflow checks:
     *   body = index_count * 16 + data_size, padded up to an 8-byte boundary.
     * Supports arbitrarily large Fedora/RHEL 10 OpenPGP v6 hybrid signatures.
     */
    sig_idx_bytes = (uint64_t)sig_nindex * 16U;
    sig_raw_body = sig_idx_bytes + (uint64_t)sig_hsize;
    if (sig_raw_body < sig_idx_bytes || sig_raw_body > (uint64_t)RPM_MAX_STORE_SIZE + (uint64_t)RPM_MAX_INDEX_COUNT * 16U) {
        return UTILITY_ERR_PROTOCOL;
    }
    sig_aligned_body = (sig_raw_body + (uint64_t)7U) & ~((uint64_t)7U);
    hdr_offset = (uint64_t)RPM_LEAD_SIZE + (uint64_t)16U + sig_aligned_body;

    meta->sig_info.sig_offset       = RPM_LEAD_SIZE;
    meta->sig_info.sig_index_count  = sig_nindex;
    meta->sig_info.sig_data_size    = sig_hsize;
    meta->sig_info.sig_aligned_size = (uint32_t)sig_aligned_body;
    meta->sig_info.hdr_offset       = (uint32_t)hdr_offset;

    /* Inspect signature tags cleanly for Crypto / OpenPGP v6 + Legacy RSA coexistence */
    if (sig_raw_body > 0 && sig_raw_body <= (uint64_t)(4UL * 1024UL * 1024UL)) {
        const unsigned char *sig_store;
        buf = (unsigned char *)malloc((size_t)sig_raw_body);
        if (!buf) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        if (rpm_read_exact_fd(fd, buf, (size_t)sig_raw_body) != 0) {
            free(buf);
            return UTILITY_ERR_TRUNCATED;
        }
        sig_store = buf + (size_t)sig_idx_bytes;

        for (i = 0; i < sig_nindex; i++) {
            const unsigned char *ent = buf + (size_t)i * 16U;
            uint32_t tag = rpm_get_be32(ent + 0);
            uint32_t typ = rpm_get_be32(ent + 4);
            uint32_t off = rpm_get_be32(ent + 8);
            uint32_t cnt = rpm_get_be32(ent + 12);

            if (i > 0 && tag <= prev_sig_tag) {
                free(buf);
                return UTILITY_ERR_PROTOCOL;
            }
            prev_sig_tag = tag;

            if (tag == RPMSIGTAG_SHA256 && typ == RPM_TYPE_STRING) {
                char tmp_hex[65];
                if (rpm_extract_store_string(sig_store, sig_hsize, off, tmp_hex, sizeof(tmp_hex)) == 0) {
                    (void)rpm_normalize_sha256_hex(tmp_hex, meta->sig_info.sig_sha256_header);
                }
            } else if (tag == RPMSIGTAG_OPENPGP &&
                       (typ == RPM_TYPE_STRING_ARRAY || typ == RPM_TYPE_STRING)) {
                utility_error_t orc = rpm_inspect_openpgp_v6_tag(
                    sig_store, sig_hsize, off, (cnt > 0U ? cnt : 1U),
                    &meta->sig_info.openpgp_sig_count,
                    &meta->sig_info.openpgp_sig_bytes
                );
                if (orc != UTILITY_SUCCESS) {
                    free(buf);
                    return orc;
                }
                meta->sig_info.has_openpgp_v6_sig = 1;
                meta->sig_info.has_pgp_sig = 1;
            } else if (tag == RPMSIGTAG_RSA) {
                if (typ == RPM_TYPE_BIN && (uint64_t)off + (uint64_t)cnt > (uint64_t)sig_hsize) {
                    free(buf);
                    return UTILITY_ERR_PROTOCOL;
                }
                meta->sig_info.has_legacy_rsa_sig = 1;
                meta->sig_info.legacy_rsa_sig_bytes = cnt;
                meta->sig_info.has_pgp_sig = 1;
            } else if (tag == RPMSIGTAG_PGP || tag == RPMSIGTAG_DSA) {
                meta->sig_info.has_pgp_sig = 1;
            }
        }
        free(buf);
        buf = NULL;
    }

    /* Seek directly to exact 8-byte-aligned Immutable Main Header */
    if (lseek(fd, (off_t)hdr_offset, SEEK_SET) != (off_t)hdr_offset) {
        return UTILITY_ERR_TRUNCATED;
    }

    /* 3. Read & Parse Immutable Main Header */
    if (rpm_read_exact_fd(fd, hdr_intro, 16) != 0) {
        return UTILITY_ERR_TRUNCATED;
    }
    if (hdr_intro[0] != RPM_HDR_MAGIC_0 || hdr_intro[1] != RPM_HDR_MAGIC_1 ||
        hdr_intro[2] != RPM_HDR_MAGIC_2 || hdr_intro[3] != RPM_HDR_MAGIC_3) {
        return UTILITY_ERR_PROTOCOL;
    }

    hdr_nindex = rpm_get_be32(hdr_intro + 8);
    hdr_hsize  = rpm_get_be32(hdr_intro + 12);
    if (hdr_nindex > RPM_MAX_INDEX_COUNT || (uint64_t)hdr_hsize > (uint64_t)RPM_MAX_STORE_SIZE) {
        return UTILITY_ERR_PROTOCOL;
    }
    hdr_idx_bytes = (uint64_t)hdr_nindex * 16U;
    if (hdr_idx_bytes + (uint64_t)hdr_hsize < hdr_idx_bytes) {
        return UTILITY_ERR_PROTOCOL;
    }

    if (hdr_idx_bytes + (uint64_t)hdr_hsize > 0) {
        const unsigned char *store;
        buf = (unsigned char *)malloc((size_t)(hdr_idx_bytes + (uint64_t)hdr_hsize));
        if (!buf) {
            return UTILITY_ERROR_MEMORY_ALLOCATION;
        }
        if (rpm_read_exact_fd(fd, buf, (size_t)(hdr_idx_bytes + (uint64_t)hdr_hsize)) != 0) {
            free(buf);
            return UTILITY_ERR_TRUNCATED;
        }
        store = buf + (size_t)hdr_idx_bytes;

        for (i = 0; i < hdr_nindex; i++) {
            const unsigned char *ent = buf + (size_t)i * 16U;
            uint32_t tag = rpm_get_be32(ent + 0);
            uint32_t typ = rpm_get_be32(ent + 4);
            uint32_t off = rpm_get_be32(ent + 8);

            /*
             * RPM v6 strict ascending header tag enforcement (tag > prev_tag).
             * Rejects out-of-order or duplicate header index entries.
             */
            if (i > 0 && tag <= prev_hdr_tag) {
                free(buf);
                return UTILITY_ERR_PROTOCOL;
            }
            prev_hdr_tag = tag;

            if (tag == RPMTAG_NAME && (typ == RPM_TYPE_STRING || typ == RPM_TYPE_I18NSTRING)) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->name, sizeof(meta->name));
            } else if (tag == RPMTAG_VERSION && typ == RPM_TYPE_STRING) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->version, sizeof(meta->version));
            } else if (tag == RPMTAG_RELEASE && typ == RPM_TYPE_STRING) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->release, sizeof(meta->release));
            } else if (tag == RPMTAG_EPOCH && typ == RPM_TYPE_INT32 && off + 4U <= hdr_hsize) {
                meta->epoch = rpm_get_be32(store + off);
                meta->has_epoch = 1;
            } else if (tag == RPMTAG_ARCH && typ == RPM_TYPE_STRING) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->arch, sizeof(meta->arch));
            } else if (tag == RPMTAG_PAYLOADFORMAT && typ == RPM_TYPE_STRING) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->payload_format, sizeof(meta->payload_format));
            } else if (tag == RPMTAG_PAYLOADCOMPRESSOR && typ == RPM_TYPE_STRING) {
                (void)rpm_extract_store_string(store, hdr_hsize, off, meta->payload_compressor, sizeof(meta->payload_compressor));
            } else if (tag == RPMTAG_PAYLOADSHA256 && typ == RPM_TYPE_STRING) {
                char tmp_hex[65];
                if (rpm_extract_store_string(store, hdr_hsize, off, tmp_hex, sizeof(tmp_hex)) != 0 ||
                    rpm_normalize_sha256_hex(tmp_hex, meta->sig_info.payload_sha256) != 0) {
                    free(buf);
                    return UTILITY_ERR_PROTOCOL;
                }
            } else if (tag == RPMTAG_PAYLOADSHA256ALT && typ == RPM_TYPE_STRING) {
                char tmp_hex[65];
                if (rpm_extract_store_string(store, hdr_hsize, off, tmp_hex, sizeof(tmp_hex)) != 0 ||
                    rpm_normalize_sha256_hex(tmp_hex, meta->sig_info.payload_sha256_alt) != 0) {
                    free(buf);
                    return UTILITY_ERR_PROTOCOL;
                }
            }
        }
        free(buf);
        buf = NULL;
    }

    if (meta->name[0] == '\0') {
        return UTILITY_ERR_PROTOCOL;
    }

    /* Format canonical EVR string: [epoch:]version[-release] */
    {
        size_t pos = 0;
        meta->evr[0] = '\0';
        if (meta->has_epoch && meta->epoch > 0U) {
            char ebuf[32];
            sprintf(ebuf, "%lu:", (unsigned long)meta->epoch);
            (void)rpm_append_str(meta->evr, sizeof(meta->evr), &pos, ebuf);
        }
        (void)rpm_append_str(meta->evr, sizeof(meta->evr), &pos, meta->version[0] ? meta->version : "0");
        if (meta->release[0] != '\0') {
            (void)rpm_append_str(meta->evr, sizeof(meta->evr), &pos, "-");
            (void)rpm_append_str(meta->evr, sizeof(meta->evr), &pos, meta->release);
        }
    }

    /* Payload begins immediately after the immutable main header store */
    meta->payload_offset = hdr_offset + (uint64_t)16U + hdr_idx_bytes + (uint64_t)hdr_hsize;
    meta->sig_info.payload_offset = (uint32_t)meta->payload_offset;

    /* Validate payload format seam (cpio default; future RPM v6 non-cpio returns NOT_IMPLEMENTED) */
    if (meta->payload_format[0] != '\0' && strcmp(meta->payload_format, "cpio") != 0) {
        return UTILITY_ERR_NOT_IMPLEMENTED;
    }

    /*
     * Guardrail #1 (Part 2): Resolve compressor from RPMTAG_PAYLOADCOMPRESSOR (tag 1125),
     * falling back to sniffing leading payload magic bytes (1F 8B gzip, FD 37 7A 58 5A 00 xz,
     * 28 B5 2F FD zstd, or 070701/070702 raw CPIO) if tag 1125 is omitted!
     */
    meta->codec_fmt = rpm_codec_from_tag(meta->payload_compressor);
    if (meta->codec_fmt == UTILITY_FMT_UNKNOWN) {
        memset(payload_magic, 0, sizeof(payload_magic));
        mread = read(fd, payload_magic, sizeof(payload_magic));
        if (mread <= 0) {
            return UTILITY_ERR_TRUNCATED;
        }
        meta->codec_fmt = rpm_sniff_payload_magic(payload_magic, (size_t)mread);
        if (meta->codec_fmt == UTILITY_FMT_UNKNOWN) {
            return UTILITY_ERR_PROTOCOL;
        }
        if (lseek(fd, (off_t)meta->payload_offset, SEEK_SET) != (off_t)meta->payload_offset) {
            return UTILITY_ERROR;
        }
    }

    return UTILITY_SUCCESS;
}

/* ============================================================================
 * 2. Authentic RPM EVR Version Comparator (epoch, ~ pre-release, ^ post-snap)
 * ========================================================================== */

static int rpm_vercmp_segment(const char *a, const char *b) {
    if (!a) a = "";
    if (!b) b = "";

    while (*a != '\0' || *b != '\0') {
        const char *sa;
        const char *sb;
        size_t la;
        size_t lb;
        int is_num_a;
        int is_num_b;

        while (*a != '\0' && !isalnum((unsigned char)*a) && *a != '~' && *a != '^') {
            a++;
        }
        while (*b != '\0' && !isalnum((unsigned char)*b) && *b != '~' && *b != '^') {
            b++;
        }

        /* Tilde (~) sorts BEFORE everything, including end-of-string */
        if (*a == '~' || *b == '~') {
            if (*a != '~') return 1;
            if (*b != '~') return -1;
            a++;
            b++;
            continue;
        }

        /* Caret (^) sorts AFTER end-of-string, BEFORE any other non-empty segment */
        if (*a == '^' || *b == '^') {
            if (*a == '\0') return -1;
            if (*b == '\0') return 1;
            if (*a != '^') return 1;
            if (*b != '^') return -1;
            a++;
            b++;
            continue;
        }

        if (*a == '\0' || *b == '\0') {
            break;
        }

        sa = a;
        sb = b;
        is_num_a = isdigit((unsigned char)*a) ? 1 : 0;
        is_num_b = isdigit((unsigned char)*b) ? 1 : 0;

        if (is_num_a) {
            while (*a != '\0' && isdigit((unsigned char)*a)) a++;
        } else {
            while (*a != '\0' && isalpha((unsigned char)*a)) a++;
        }
        if (is_num_b) {
            while (*b != '\0' && isdigit((unsigned char)*b)) b++;
        } else {
            while (*b != '\0' && isalpha((unsigned char)*b)) b++;
        }

        /* Numeric segments always beat alphabetic segments in RPM */
        if (is_num_a != is_num_b) {
            return is_num_a ? 1 : -1;
        }

        if (is_num_a) {
            while (sa < a && *sa == '0') sa++;
            while (sb < b && *sb == '0') sb++;
            la = (size_t)(a - sa);
            lb = (size_t)(b - sb);
            if (la != lb) {
                return (la > lb) ? 1 : -1;
            }
            if (la > 0) {
                int c = memcmp(sa, sb, la);
                if (c != 0) return (c < 0) ? -1 : 1;
            }
        } else {
            size_t minl;
            int c;
            la = (size_t)(a - sa);
            lb = (size_t)(b - sb);
            minl = (la < lb) ? la : lb;
            c = memcmp(sa, sb, minl);
            if (c != 0) return (c < 0) ? -1 : 1;
            if (la != lb) return (la > lb) ? 1 : -1;
        }
    }

    if (*a == '\0' && *b == '\0') return 0;
    return (*a != '\0') ? 1 : -1;
}

static void rpm_split_evr(
    const char *evr,
    uint64_t *out_epoch,
    char *out_ver,
    size_t ver_sz,
    char *out_rel,
    size_t rel_sz,
    int *out_has_rel
) {
    const char *p = evr ? evr : "";
    const char *colon;
    const char *dash;
    size_t vlen;

    *out_epoch = 0;
    out_ver[0] = '\0';
    out_rel[0] = '\0';
    *out_has_rel = 0;

    colon = strchr(p, ':');
    if (colon) {
        const char *q = p;
        int all_digits = (colon > p) ? 1 : 0;
        while (q < colon) {
            if (!isdigit((unsigned char)*q)) {
                all_digits = 0;
                break;
            }
            q++;
        }
        if (all_digits) {
            uint64_t ep = 0;
            q = p;
            while (q < colon) {
                ep = ep * 10U + (uint64_t)(*q - '0');
                q++;
            }
            *out_epoch = ep;
            p = colon + 1;
        }
    }

    dash = strrchr(p, '-');
    if (dash) {
        vlen = (size_t)(dash - p);
        if (vlen >= ver_sz) vlen = ver_sz - 1;
        memcpy(out_ver, p, vlen);
        out_ver[vlen] = '\0';
        rpm_copy_field(out_rel, rel_sz, dash + 1);
        *out_has_rel = 1;
    } else {
        rpm_copy_field(out_ver, ver_sz, p);
    }
}

int utility_tri_pkg_rpm_vercmp(const char *v1, const char *v2) {
    uint64_t e1 = 0, e2 = 0;
    char ver1[128], ver2[128];
    char rel1[128], rel2[128];
    int has_r1 = 0, has_r2 = 0;
    int cmp;

    rpm_split_evr(v1, &e1, ver1, sizeof(ver1), rel1, sizeof(rel1), &has_r1);
    rpm_split_evr(v2, &e2, ver2, sizeof(ver2), rel2, sizeof(rel2), &has_r2);

    if (e1 != e2) {
        return (e1 > e2) ? 1 : -1;
    }
    cmp = rpm_vercmp_segment(ver1, ver2);
    if (cmp != 0) {
        return cmp;
    }
    if (has_r1 || has_r2) {
        return rpm_vercmp_segment(rel1, rel2);
    }
    return 0;
}

/* ============================================================================
 * 3. Streaming Pure-C89 XML Parsers for repomd.xml and primary.xml
 * ========================================================================== */

static void rpm_xml_unescape(char *s) {
    char *r = s;
    char *w = s;
    if (!s) return;
    while (*r != '\0') {
        if (*r == '&') {
            if (strncmp(r, "&amp;", 5) == 0) {
                *w++ = '&'; r += 5; continue;
            }
            if (strncmp(r, "&lt;", 4) == 0) {
                *w++ = '<'; r += 4; continue;
            }
            if (strncmp(r, "&gt;", 4) == 0) {
                *w++ = '>'; r += 4; continue;
            }
            if (strncmp(r, "&quot;", 6) == 0) {
                *w++ = '"'; r += 6; continue;
            }
            if (strncmp(r, "&apos;", 6) == 0) {
                *w++ = '\''; r += 6; continue;
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

/* Extract attribute value (attr="val" or attr='val') from inside an XML tag string */
static int rpm_xml_get_attr(
    const char *tag_body,
    const char *attr_name,
    char *out_buf,
    size_t out_sz
) {
    size_t alen;
    const char *p;

    if (!tag_body || !attr_name || !out_buf || out_sz == 0) {
        return -1;
    }
    out_buf[0] = '\0';
    alen = strlen(attr_name);
    p = tag_body;

    while (*p != '\0') {
        while (*p != '\0' && isspace((unsigned char)*p)) p++;
        if (strncmp(p, attr_name, alen) == 0 &&
            (p[alen] == '=' || isspace((unsigned char)p[alen]))) {
            const char *q = p + alen;
            char quote;
            size_t len = 0;
            while (*q != '\0' && isspace((unsigned char)*q)) q++;
            if (*q != '=') {
                p++;
                continue;
            }
            q++;
            while (*q != '\0' && isspace((unsigned char)*q)) q++;
            if (*q != '"' && *q != '\'') {
                return -1;
            }
            quote = *q++;
            while (q[len] != '\0' && q[len] != quote) {
                len++;
            }
            if (len >= out_sz) {
                len = out_sz - 1;
            }
            memcpy(out_buf, q, len);
            out_buf[len] = '\0';
            rpm_xml_unescape(out_buf);
            return 0;
        }
        while (*p != '\0' && !isspace((unsigned char)*p)) {
            if (*p == '"' || *p == '\'') {
                char qch = *p++;
                while (*p != '\0' && *p != qch) p++;
                if (*p == qch) p++;
            } else {
                p++;
            }
        }
    }
    return -1;
}

static void rpm_xml_tag_name(const char *tag_body, char *out_name, size_t out_sz, int *out_is_close) {
    const char *p = tag_body;
    size_t len = 0;

    *out_is_close = 0;
    out_name[0] = '\0';
    if (!p) return;
    while (*p != '\0' && isspace((unsigned char)*p)) p++;
    if (*p == '/') {
        *out_is_close = 1;
        p++;
    }
    while (*p != '\0' && !isspace((unsigned char)*p) && *p != '/' && *p != '>') {
        if (len + 1 < out_sz) {
            out_name[len++] = *p;
        }
        p++;
    }
    out_name[len] = '\0';
}

/* --- 3A. repomd.xml Parser (Primary + Secondary Repodata Seam) --- */

typedef struct {
    int  in_tag;
    char tag_buf[2048];
    size_t tag_len;
    char text_buf[256];
    size_t text_len;
    int  in_data;
    char cur_type[64];
    char cur_href[UTILITY_CFG_PATH_MAX];
    char cur_sha[65];
    int  capture_checksum;
    char primary_href[UTILITY_CFG_PATH_MAX];
    char primary_sha256[65];
    int  found_primary;
} rpm_repomd_parser_t;

static void rpm_repomd_handle_tag(rpm_repomd_parser_t *p) {
    char tname[64];
    int is_close = 0;

    p->tag_buf[p->tag_len] = '\0';
    if (p->tag_buf[0] == '?' || p->tag_buf[0] == '!') {
        return;
    }
    rpm_xml_tag_name(p->tag_buf, tname, sizeof(tname), &is_close);

    if (!is_close && strcmp(tname, "data") == 0) {
        p->in_data = 1;
        p->cur_type[0] = '\0';
        p->cur_href[0] = '\0';
        p->cur_sha[0] = '\0';
        p->capture_checksum = 0;
        (void)rpm_xml_get_attr(p->tag_buf, "type", p->cur_type, sizeof(p->cur_type));
    } else if (is_close && strcmp(tname, "data") == 0) {
        if (p->in_data && p->cur_type[0] != '\0' && p->cur_href[0] != '\0') {
            if (strcmp(p->cur_type, "primary") == 0 && !p->found_primary) {
                rpm_copy_field(p->primary_href, sizeof(p->primary_href), p->cur_href);
                rpm_copy_field(p->primary_sha256, sizeof(p->primary_sha256), p->cur_sha);
                p->found_primary = 1;
            } else if (s_rpm_hooks_active && s_rpm_hooks.repodata_hook) {
                /* Forward extension seam for filelists, other, modules, etc. */
                (void)s_rpm_hooks.repodata_hook(
                    p->cur_type, p->cur_href, p->cur_sha, s_rpm_hooks.repodata_ctx
                );
            }
        }
        p->in_data = 0;
        p->capture_checksum = 0;
    } else if (p->in_data && !is_close && strcmp(tname, "location") == 0) {
        (void)rpm_xml_get_attr(p->tag_buf, "href", p->cur_href, sizeof(p->cur_href));
    } else if (p->in_data && !is_close && strcmp(tname, "checksum") == 0) {
        char ctype[32];
        if (rpm_xml_get_attr(p->tag_buf, "type", ctype, sizeof(ctype)) == 0 &&
            strcmp(ctype, "sha256") == 0) {
            p->capture_checksum = 1;
            p->text_len = 0;
            p->text_buf[0] = '\0';
        }
    } else if (p->in_data && is_close && strcmp(tname, "checksum") == 0) {
        if (p->capture_checksum) {
            p->text_buf[p->text_len] = '\0';
            rpm_copy_field(p->cur_sha, sizeof(p->cur_sha), p->text_buf);
            p->capture_checksum = 0;
        }
    }
}

static long rpm_repomd_sink_write(const void *buf, size_t len, void *ctx) {
    rpm_repomd_parser_t *p = (rpm_repomd_parser_t *)ctx;
    const unsigned char *data = (const unsigned char *)buf;
    size_t i;

    if (!p) return (long)UTILITY_ERROR_NULL_POINTER;
    if (!buf && len == 0) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        char c = (char)data[i];
        if (p->in_tag) {
            if (c == '>') {
                rpm_repomd_handle_tag(p);
                p->in_tag = 0;
                p->tag_len = 0;
            } else if (p->tag_len + 1 < sizeof(p->tag_buf)) {
                p->tag_buf[p->tag_len++] = c;
            }
        } else {
            if (c == '<') {
                p->in_tag = 1;
                p->tag_len = 0;
            } else if (p->capture_checksum && p->text_len + 1 < sizeof(p->text_buf)) {
                p->text_buf[p->text_len++] = c;
            }
        }
    }
    return (long)len;
}

/* --- 3B. Streaming primary.xml Push-Sink Parser -> utility_pkg_record_t[] --- */

typedef enum {
    RPM_XML_CAP_NONE = 0,
    RPM_XML_CAP_NAME = 1,
    RPM_XML_CAP_ARCH = 2,
    RPM_XML_CAP_SHA  = 3
} rpm_xml_cap_t;

typedef struct {
    utility_pkg_record_t *records;
    size_t                count;
    size_t                cap;
    utility_pkg_record_t  cur;
    int                   in_pkg;
    int                   is_rpm_pkg;
    int                   in_tag;
    char                  tag_buf[4096];
    size_t                tag_len;
    rpm_xml_cap_t         cap_field;
    char                  text_buf[512];
    size_t                text_len;
    int                   oom;
} rpm_primary_parser_t;

static void rpm_primary_commit_pkg(rpm_primary_parser_t *p) {
    if (!p->in_pkg || !p->is_rpm_pkg || p->cur.name[0] == '\0') {
        memset(&p->cur, 0, sizeof(p->cur));
        p->in_pkg = 0;
        p->is_rpm_pkg = 0;
        return;
    }
    if (p->count == p->cap) {
        size_t new_cap = (p->cap == 0) ? 64U : (p->cap * 2U);
        utility_pkg_record_t *nr;
        if (new_cap > 500000U) {
            p->oom = 1;
            return;
        }
        nr = (utility_pkg_record_t *)realloc(p->records, new_cap * sizeof(utility_pkg_record_t));
        if (!nr) {
            p->oom = 1;
            return;
        }
        p->records = nr;
        p->cap = new_cap;
    }
    p->records[p->count++] = p->cur;
    memset(&p->cur, 0, sizeof(p->cur));
    p->in_pkg = 0;
    p->is_rpm_pkg = 0;
}

static void rpm_primary_handle_tag(rpm_primary_parser_t *p) {
    char tname[64];
    int is_close = 0;

    p->tag_buf[p->tag_len] = '\0';
    if (p->tag_buf[0] == '?' || p->tag_buf[0] == '!') {
        return;
    }
    rpm_xml_tag_name(p->tag_buf, tname, sizeof(tname), &is_close);

    if (!is_close && strcmp(tname, "package") == 0) {
        char ptype[32];
        memset(&p->cur, 0, sizeof(p->cur));
        p->in_pkg = 1;
        p->cap_field = RPM_XML_CAP_NONE;
        if (rpm_xml_get_attr(p->tag_buf, "type", ptype, sizeof(ptype)) == 0) {
            p->is_rpm_pkg = (strcmp(ptype, "rpm") == 0) ? 1 : 0;
        } else {
            p->is_rpm_pkg = 1;
        }
        return;
    }
    if (is_close && strcmp(tname, "package") == 0) {
        p->cap_field = RPM_XML_CAP_NONE;
        rpm_primary_commit_pkg(p);
        return;
    }
    if (!p->in_pkg || !p->is_rpm_pkg) {
        return;
    }

    if (!is_close) {
        if (strcmp(tname, "name") == 0) {
            p->cap_field = RPM_XML_CAP_NAME;
            p->text_len = 0;
            p->text_buf[0] = '\0';
        } else if (strcmp(tname, "arch") == 0) {
            p->cap_field = RPM_XML_CAP_ARCH;
            p->text_len = 0;
            p->text_buf[0] = '\0';
        } else if (strcmp(tname, "checksum") == 0) {
            char ctype[32];
            if (rpm_xml_get_attr(p->tag_buf, "type", ctype, sizeof(ctype)) == 0 &&
                strcmp(ctype, "sha256") == 0) {
                p->cap_field = RPM_XML_CAP_SHA;
                p->text_len = 0;
                p->text_buf[0] = '\0';
            }
        } else if (strcmp(tname, "version") == 0) {
            char ep[32], ver[64], rel[64];
            size_t pos = 0;
            ep[0] = '\0'; ver[0] = '\0'; rel[0] = '\0';
            (void)rpm_xml_get_attr(p->tag_buf, "epoch", ep, sizeof(ep));
            (void)rpm_xml_get_attr(p->tag_buf, "ver", ver, sizeof(ver));
            (void)rpm_xml_get_attr(p->tag_buf, "rel", rel, sizeof(rel));
            p->cur.version[0] = '\0';
            if (ep[0] != '\0' && strcmp(ep, "0") != 0) {
                (void)rpm_append_str(p->cur.version, sizeof(p->cur.version), &pos, ep);
                (void)rpm_append_str(p->cur.version, sizeof(p->cur.version), &pos, ":");
            }
            (void)rpm_append_str(p->cur.version, sizeof(p->cur.version), &pos, ver[0] ? ver : "0");
            if (rel[0] != '\0') {
                (void)rpm_append_str(p->cur.version, sizeof(p->cur.version), &pos, "-");
                (void)rpm_append_str(p->cur.version, sizeof(p->cur.version), &pos, rel);
            }
        } else if (strcmp(tname, "size") == 0) {
            char psz[32];
            if (rpm_xml_get_attr(p->tag_buf, "package", psz, sizeof(psz)) == 0) {
                const char *s = psz;
                uint64_t val = 0;
                while (*s >= '0' && *s <= '9') {
                    val = val * 10U + (uint64_t)(*s - '0');
                    s++;
                }
                p->cur.size = val;
            }
        } else if (strcmp(tname, "location") == 0) {
            char href[UTILITY_PKG_FILE_MAX];
            if (rpm_xml_get_attr(p->tag_buf, "href", href, sizeof(href)) == 0) {
                rpm_copy_field(p->cur.filename, sizeof(p->cur.filename), href);
            }
        }
    } else {
        if (strcmp(tname, "name") == 0 && p->cap_field == RPM_XML_CAP_NAME) {
            p->text_buf[p->text_len] = '\0';
            rpm_xml_unescape(p->text_buf);
            rpm_copy_field(p->cur.name, sizeof(p->cur.name), p->text_buf);
            p->cap_field = RPM_XML_CAP_NONE;
        } else if (strcmp(tname, "arch") == 0 && p->cap_field == RPM_XML_CAP_ARCH) {
            p->text_buf[p->text_len] = '\0';
            rpm_xml_unescape(p->text_buf);
            rpm_copy_field(p->cur.arch, sizeof(p->cur.arch), p->text_buf);
            p->cap_field = RPM_XML_CAP_NONE;
        } else if (strcmp(tname, "checksum") == 0 && p->cap_field == RPM_XML_CAP_SHA) {
            p->text_buf[p->text_len] = '\0';
            rpm_copy_field(p->cur.sha256, sizeof(p->cur.sha256), p->text_buf);
            p->cap_field = RPM_XML_CAP_NONE;
        }
    }
}

static long rpm_primary_sink_write(const void *buf, size_t len, void *ctx) {
    rpm_primary_parser_t *p = (rpm_primary_parser_t *)ctx;
    const unsigned char *data = (const unsigned char *)buf;
    size_t i;

    if (!p) return (long)UTILITY_ERROR_NULL_POINTER;
    if (!buf && len == 0) {
        return p->oom ? (long)UTILITY_ERROR_MEMORY_ALLOCATION : 0;
    }
    if (p->oom) {
        return (long)UTILITY_ERROR_MEMORY_ALLOCATION;
    }

    for (i = 0; i < len; i++) {
        char c = (char)data[i];
        if (p->in_tag) {
            if (c == '>') {
                rpm_primary_handle_tag(p);
                p->in_tag = 0;
                p->tag_len = 0;
                if (p->oom) {
                    return (long)UTILITY_ERROR_MEMORY_ALLOCATION;
                }
            } else if (p->tag_len + 1 < sizeof(p->tag_buf)) {
                p->tag_buf[p->tag_len++] = c;
            }
        } else {
            if (c == '<') {
                p->in_tag = 1;
                p->tag_len = 0;
            } else if (p->cap_field != RPM_XML_CAP_NONE && p->text_len + 1 < sizeof(p->text_buf)) {
                p->text_buf[p->text_len++] = c;
            }
        }
    }
    return (long)len;
}

static utility_decomp_codec_t rpm_detect_file_codec(const char *path, int fd) {
    utility_decomp_codec_t codec = utility_decomp_codec_from_name(path);
    unsigned char magic[6];
    ssize_t n;

    if (codec != UTILITY_CODEC_RAW) {
        return codec;
    }
    memset(magic, 0, sizeof(magic));
    n = read(fd, magic, sizeof(magic));
    (void)lseek(fd, 0, SEEK_SET);
    if (n >= 2 && magic[0] == 0x1FU && magic[1] == 0x8BU) {
        return UTILITY_CODEC_GZIP;
    }
    if (n >= 6 && magic[0] == 0xFDU && magic[1] == 0x37U && magic[2] == 0x7AU &&
        magic[3] == 0x58U && magic[4] == 0x5AU && magic[5] == 0x00U) {
        return UTILITY_CODEC_XZ;
    }
    if (n >= 4 && magic[0] == 0x28U && magic[1] == 0xB5U &&
        magic[2] == 0x2FU && magic[3] == 0xFDU) {
        return UTILITY_CODEC_ZSTD;
    }
    return UTILITY_CODEC_RAW;
}

static utility_error_t rpm_index_from_file(
    const utility_tri_cfg_t *cfg,
    const char *packages_path,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    rpm_primary_parser_t parser;
    utility_decomp_sink_t decomp_sink;
    utility_decomp_codec_t codec;
    utility_stream_t in_s;
    utility_raw_fd_ctx_t fd_ctx;
    int fd;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg || !packages_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    fd = open(packages_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }

    codec = rpm_detect_file_codec(packages_path, fd);
    memset(&parser, 0, sizeof(parser));
    rc = utility_decomp_sink_init(
        &decomp_sink,
        codec,
        rpm_primary_sink_write,
        &parser,
        (uint64_t)(256UL * 1024UL * 1024UL)
    );
    if (rc != UTILITY_SUCCESS) {
        close(fd);
        return rc;
    }

    utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
    rc = utility_stream_pump_to_sink(&in_s, utility_decomp_sink_write, &decomp_sink, NULL);
    utility_rawmatter_close(&in_s);
    utility_decomp_sink_destroy(&decomp_sink);

    if (rc != UTILITY_SUCCESS || parser.oom) {
        free(parser.records);
        return parser.oom ? UTILITY_ERROR_MEMORY_ALLOCATION : rc;
    }

    rc = utility_tri_pkg_write_binary_stores(&paths, parser.records, parser.count);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)parser.count;
    }
    free(parser.records);
    return rc;
}

static const char *rpm_effective_mirror(const utility_tri_cfg_t *cfg) {
    if (!cfg) {
        return UTILITY_DEFAULT_FEDORA_MIRROR_URL;
    }
    if (cfg->fedora_mirror_url[0] != '\0') {
        return cfg->fedora_mirror_url;
    }
    return cfg->mirror_url;
}

static utility_error_t rpm_sync_index(
    const utility_tri_cfg_t *cfg,
    utility_progress_fn progress_cb,
    void *progress_ctx,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    utility_net_session_t *session;
    const char *raw_mirror;
    char mirror_clean[UTILITY_CFG_URL_MAX];
    char repomd_url[UTILITY_CFG_URL_MAX];
    char primary_url[UTILITY_CFG_URL_MAX];
    size_t mlen;
    rpm_repomd_parser_t repomd;
    rpm_primary_parser_t primary;
    utility_decomp_sink_t decomp_sink;
    utility_decomp_codec_t codec;
    utility_net_req_t req;
    utility_net_resp_t resp;
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0;
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    raw_mirror = rpm_effective_mirror(cfg);
    mlen = strlen(raw_mirror);
    while (mlen > 1 && raw_mirror[mlen - 1] == '/') {
        mlen--;
    }
    if (mlen == 0 || mlen >= sizeof(mirror_clean)) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    memcpy(mirror_clean, raw_mirror, mlen);
    mirror_clean[mlen] = '\0';

    {
        size_t pos = 0;
        repomd_url[0] = '\0';
        if (rpm_append_str(repomd_url, sizeof(repomd_url), &pos, mirror_clean) != 0 ||
            rpm_append_str(repomd_url, sizeof(repomd_url), &pos, "/repodata/repomd.xml") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    session = utility_net_session_create(cfg, UTILITY_PROTO_AUTO);
    if (!session) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }

    /* Step 1: Fetch and stream-parse repodata/repomd.xml */
    memset(&repomd, 0, sizeof(repomd));
    memset(&req, 0, sizeof(req));
    req.method = "GET";
    req.url = repomd_url;
    req.body_sink = rpm_repomd_sink_write;
    req.body_sink_ctx = &repomd;
    req.progress_cb = progress_cb;
    req.progress_ctx = progress_ctx;

    rc = utility_net_execute(session, &req, &resp);
    if (rc != UTILITY_SUCCESS || resp.status_code != 200 || !repomd.found_primary) {
        utility_net_session_destroy(session);
        return (rc != UTILITY_SUCCESS) ? rc : UTILITY_ERR_NET;
    }

    if (!rpm_path_is_jailed(repomd.primary_href, NULL) || repomd.primary_href[0] == '/') {
        utility_net_session_destroy(session);
        return UTILITY_ERROR_INVALID_INPUT;
    }

    {
        size_t pos = 0;
        primary_url[0] = '\0';
        if (rpm_append_str(primary_url, sizeof(primary_url), &pos, mirror_clean) != 0 ||
            rpm_append_str(primary_url, sizeof(primary_url), &pos, "/") != 0 ||
            rpm_append_str(primary_url, sizeof(primary_url), &pos, repomd.primary_href) != 0) {
            utility_net_session_destroy(session);
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    /* Step 2: Stream-fetch and decompress primary.xml[.gz|.xz|.zst] -> binary stores */
    codec = utility_decomp_codec_from_name(repomd.primary_href);
    memset(&primary, 0, sizeof(primary));
    rc = utility_decomp_sink_init(
        &decomp_sink,
        codec,
        rpm_primary_sink_write,
        &primary,
        (uint64_t)(256UL * 1024UL * 1024UL)
    );
    if (rc != UTILITY_SUCCESS) {
        utility_net_session_destroy(session);
        return rc;
    }

    memset(&req, 0, sizeof(req));
    req.method = "GET";
    req.url = primary_url;
    req.body_sink = utility_decomp_sink_write;
    req.body_sink_ctx = &decomp_sink;
    req.progress_cb = progress_cb;
    req.progress_ctx = progress_ctx;

    rc = utility_net_execute(session, &req, &resp);
    utility_decomp_sink_destroy(&decomp_sink);
    utility_net_session_destroy(session);

    if (rc != UTILITY_SUCCESS || resp.status_code != 200 || primary.oom) {
        free(primary.records);
        return primary.oom ? UTILITY_ERROR_MEMORY_ALLOCATION
                           : (rc != UTILITY_SUCCESS ? rc : UTILITY_ERR_NET);
    }

    rc = utility_tri_pkg_write_binary_stores(&paths, primary.records, primary.count);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)primary.count;
    }
    free(primary.records);
    return rc;
}

static utility_error_t rpm_build_download_jobs(
    const utility_tri_cfg_t *cfg,
    const char *const *pkg_names,
    size_t pkg_count,
    utility_dl_job_t *out_jobs,
    char (*url_bufs)[UTILITY_CFG_URL_MAX],
    char (*dest_bufs)[UTILITY_CFG_PATH_MAX],
    char (*sha_bufs)[65],
    size_t *out_job_count
) {
    utility_repo_paths_t paths;
    const char *raw_mirror;
    char mirror_clean[UTILITY_CFG_URL_MAX];
    size_t mlen;
    size_t i;
    size_t built = 0;
    utility_error_t rc;

    if (out_job_count) *out_job_count = 0;
    if (!cfg || !pkg_names || !out_jobs || !url_bufs || !dest_bufs || !sha_bufs) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    rc = utility_tri_pkg_mkdir_p(paths.cache_dir, 0755);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    raw_mirror = rpm_effective_mirror(cfg);
    mlen = strlen(raw_mirror);
    while (mlen > 1 && raw_mirror[mlen - 1] == '/') {
        mlen--;
    }
    if (mlen == 0 || mlen >= sizeof(mirror_clean)) {
        return UTILITY_ERROR_BUFFER_OVERFLOW;
    }
    memcpy(mirror_clean, raw_mirror, mlen);
    mirror_clean[mlen] = '\0';

    for (i = 0; i < pkg_count; i++) {
        utility_pkg_record_t rec;
        const char *base_name;

        rc = utility_pkginfo_lookup(paths.pkginfo_bin, pkg_names[i], &rec);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
        if (rec.filename[0] == '\0' || strstr(rec.filename, "..") != NULL) {
            return UTILITY_ERROR_INVALID_INPUT;
        }

        {
            size_t upos = 0;
            size_t dpos = 0;
            url_bufs[built][0] = '\0';
            dest_bufs[built][0] = '\0';
            if (rpm_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, mirror_clean) != 0 ||
                rpm_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, "/") != 0 ||
                rpm_append_str(url_bufs[built], UTILITY_CFG_URL_MAX, &upos, rec.filename) != 0) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }

            base_name = strrchr(rec.filename, '/');
            base_name = base_name ? (base_name + 1) : rec.filename;
            if (rpm_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, paths.cache_dir) != 0 ||
                rpm_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, "/") != 0 ||
                rpm_append_str(dest_bufs[built], UTILITY_CFG_PATH_MAX, &dpos, base_name) != 0) {
                return UTILITY_ERROR_BUFFER_OVERFLOW;
            }
        }

        memcpy(sha_bufs[built], rec.sha256, 65);

        memset(&out_jobs[built], 0, sizeof(out_jobs[built]));
        out_jobs[built].url = url_bufs[built];
        out_jobs[built].dest_path = dest_bufs[built];
        out_jobs[built].expected_sha256 = (sha_bufs[built][0] != '\0') ? sha_bufs[built] : NULL;
        out_jobs[built].expected_size = rec.size;
        built++;
    }

    if (out_job_count) {
        *out_job_count = built;
    }
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * 4. Gate 4A (Zero-Disk-Touch In-Memory CPIO Audit) & Gate 4B (Jailed Commit)
 *    with Guardrail #2: SVR4 CPIO nlink > 1 Deferred-Payload Hardlink Tracking
 * ========================================================================== */

typedef struct {
    char *path;
    int   is_dir;
} rpm_manifest_entry_t;

typedef struct {
    unsigned long devmajor;
    unsigned long devminor;
    unsigned long ino;
    mode_t        mode;
    char         *full_path;
    int           resolved; /* 1 if materialized (written or linked) */
    int           carrier;  /* 1 if this entry received actual payload bytes */
} rpm_hlink_item_t;

typedef struct {
    rpm_hlink_item_t *items;
    size_t            count;
    size_t            cap;
} rpm_hlink_table_t;

static void rpm_hlink_free(rpm_hlink_table_t *tbl) {
    size_t i;
    if (!tbl || !tbl->items) return;
    for (i = 0; i < tbl->count; i++) {
        free(tbl->items[i].full_path);
    }
    free(tbl->items);
    tbl->items = NULL;
    tbl->count = 0;
    tbl->cap = 0;
}

static int rpm_hlink_add(
    rpm_hlink_table_t *tbl,
    unsigned long devmajor,
    unsigned long devminor,
    unsigned long ino,
    mode_t mode,
    const char *full_path,
    int resolved,
    int carrier
) {
    char *dup;
    if (!tbl || !full_path) return -1;
    if (tbl->count == tbl->cap) {
        size_t ncap = (tbl->cap == 0) ? 16U : (tbl->cap * 2U);
        rpm_hlink_item_t *ni = (rpm_hlink_item_t *)realloc(tbl->items, ncap * sizeof(rpm_hlink_item_t));
        if (!ni) return -1;
        tbl->items = ni;
        tbl->cap = ncap;
    }
    dup = (char *)malloc(strlen(full_path) + 1U);
    if (!dup) return -1;
    strcpy(dup, full_path);
    tbl->items[tbl->count].devmajor  = devmajor;
    tbl->items[tbl->count].devminor  = devminor;
    tbl->items[tbl->count].ino       = ino;
    tbl->items[tbl->count].mode      = mode;
    tbl->items[tbl->count].full_path = dup;
    tbl->items[tbl->count].resolved  = resolved;
    tbl->items[tbl->count].carrier   = carrier;
    tbl->count++;
    return 0;
}

static const char *rpm_hlink_find_carrier(
    const rpm_hlink_table_t *tbl,
    unsigned long devmajor,
    unsigned long devminor,
    unsigned long ino
) {
    size_t i;
    if (!tbl) return NULL;
    for (i = 0; i < tbl->count; i++) {
        if (tbl->items[i].carrier &&
            tbl->items[i].devmajor == devmajor &&
            tbl->items[i].devminor == devminor &&
            tbl->items[i].ino == ino) {
            return tbl->items[i].full_path;
        }
    }
    return NULL;
}

typedef struct {
    const char           *expected_arch;
    const char           *effective_elf_arch;
    rpm_manifest_entry_t *manifest;
    size_t                manifest_count;
    size_t                manifest_cap;
    rpm_hlink_table_t     hlinks;
    utility_error_t       audit_err;
} rpm_audit_ctx_t;

static void rpm_audit_free(rpm_audit_ctx_t *actx) {
    size_t i;
    if (!actx) return;
    for (i = 0; i < actx->manifest_count; i++) {
        free(actx->manifest[i].path);
    }
    free(actx->manifest);
    actx->manifest = NULL;
    actx->manifest_count = 0;
    actx->manifest_cap = 0;
    rpm_hlink_free(&actx->hlinks);
}

static int rpm_audit_record_manifest(rpm_audit_ctx_t *actx, const char *path, int is_dir) {
    const char *p = path;
    size_t len;
    char *dup;

    if (!actx || !path) return 0;
    while (p[0] == '.' && p[1] == '/') p += 2;
    while (*p == '/') p++;
    len = strlen(p);
    while (len > 0 && p[len - 1] == '/') len--;
    if (len == 0 || strcmp(p, ".") == 0) {
        return 0;
    }

    if (actx->manifest_count == actx->manifest_cap) {
        size_t ncap = (actx->manifest_cap == 0) ? 32U : (actx->manifest_cap * 2U);
        rpm_manifest_entry_t *nm = (rpm_manifest_entry_t *)realloc(
            actx->manifest, ncap * sizeof(rpm_manifest_entry_t)
        );
        if (!nm) return -1;
        actx->manifest = nm;
        actx->manifest_cap = ncap;
    }
    dup = (char *)malloc(len + 1U);
    if (!dup) return -1;
    memcpy(dup, p, len);
    dup[len] = '\0';
    actx->manifest[actx->manifest_count].path = dup;
    actx->manifest[actx->manifest_count].is_dir = is_dir;
    actx->manifest_count++;
    return 0;
}

static utility_matter_status_t rpm_audit_cpio_cb(
    const utility_cpio_entry_t *entry,
    utility_stream_t           *payload_stream,
    void                       *user_ctx
) {
    rpm_audit_ctx_t *actx = (rpm_audit_ctx_t *)user_ctx;

    if (!entry || !actx) {
        return UTILITY_MATTER_ERR_INVAL;
    }
    if (!rpm_path_is_jailed(entry->path, entry->linkname)) {
        actx->audit_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    if (rpm_audit_record_manifest(actx, entry->path, (entry->type == UTILITY_ENTRY_DIR) ? 1 : 0) != 0) {
        actx->audit_err = UTILITY_ERROR_MEMORY_ALLOCATION;
        return UTILITY_MATTER_ERR_NOMEM;
    }

    /* Track nlink > 1 shared-ino hardlink groups during Gate 4A audit */
    if (entry->type == UTILITY_ENTRY_REG && entry->hdr.nlink > 1UL) {
        if (rpm_hlink_add(
                &actx->hlinks,
                entry->hdr.devmajor,
                entry->hdr.devminor,
                entry->hdr.ino,
                (mode_t)(entry->hdr.mode & 07777UL),
                entry->path,
                0,
                (entry->hdr.filesize > 0UL) ? 1 : 0) != 0) {
            actx->audit_err = UTILITY_ERROR_MEMORY_ALLOCATION;
            return UTILITY_MATTER_ERR_NOMEM;
        }
    }

    /* Inspect first 64 bytes of every regular file with payload for ELF e_machine ArchGate */
    if (entry->type == UTILITY_ENTRY_REG && payload_stream && entry->hdr.filesize >= 20UL) {
        unsigned char elf_hdr[64];
        size_t got = 0;
        size_t want = (entry->hdr.filesize < 64UL) ? (size_t)entry->hdr.filesize : 64U;

        while (got < want) {
            size_t chunk = 0;
            utility_matter_status_t st = utility_rawmatter_read(
                payload_stream, elf_hdr + got, want - got, &chunk
            );
            if (st != UTILITY_MATTER_OK) {
                actx->audit_err = UTILITY_ERROR;
                return st;
            }
            if (chunk == 0) break;
            got += chunk;
        }

        if (utility_tri_pkg_check_elf_arch(elf_hdr, got, actx->effective_elf_arch) != UTILITY_SUCCESS) {
            actx->audit_err = UTILITY_ERR_ARCH_MISMATCH;
            return UTILITY_MATTER_ERR_FORMAT;
        }
    }

    return UTILITY_MATTER_OK;
}

/* --- Gate 4B: Jailed CPIO Extraction with Deferred Hardlink Materialization --- */

typedef struct {
    const char        *target_root;
    rpm_hlink_table_t  hlinks;
    utility_error_t    extract_err;
} rpm_extract_ctx_t;

static int rpm_ensure_parent_dir(const char *full_path) {
    char parent[PATH_MAX];
    char *slash;
    size_t len = strlen(full_path);
    if (len >= sizeof(parent)) return -1;
    memcpy(parent, full_path, len + 1U);
    slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        if (utility_tri_pkg_mkdir_p(parent, 0755) != UTILITY_SUCCESS) {
            return -1;
        }
    }
    return 0;
}

static utility_matter_status_t rpm_write_stream_file(
    const char *full_path,
    mode_t mode,
    utility_stream_t *payload_stream,
    unsigned long filesize
) {
    int out_fd;
    mode_t fmode = (mode != 0) ? mode : 0644;

    if (rpm_ensure_parent_dir(full_path) != 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    (void)unlink(full_path);
    out_fd = open(full_path, O_WRONLY | O_CREAT | O_TRUNC, fmode);
    if (out_fd < 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    if (payload_stream && filesize > 0UL) {
        unsigned char buf[8192];
        size_t got = 0;
        for (;;) {
            utility_matter_status_t st = utility_rawmatter_read(payload_stream, buf, sizeof(buf), &got);
            if (st != UTILITY_MATTER_OK) {
                close(out_fd);
                return st;
            }
            if (got == 0) break;
            {
                size_t off = 0;
                while (off < got) {
                    ssize_t w = write(out_fd, buf + off, got - off);
                    if (w < 0) {
                        if (errno == EINTR) continue;
                        close(out_fd);
                        return UTILITY_MATTER_ERR_IO;
                    }
                    off += (size_t)w;
                }
            }
        }
    }
    (void)chmod(full_path, fmode);
    close(out_fd);
    return UTILITY_MATTER_OK;
}

static utility_matter_status_t rpm_extract_cpio_cb(
    const utility_cpio_entry_t *entry,
    utility_stream_t           *payload_stream,
    void                       *user_ctx
) {
    rpm_extract_ctx_t *ectx = (rpm_extract_ctx_t *)user_ctx;
    const char *rel;
    char full[PATH_MAX];
    size_t pos = 0;
    mode_t fmode;

    if (!entry || !ectx) {
        return UTILITY_MATTER_ERR_INVAL;
    }
    if (!rpm_path_is_jailed(entry->path, entry->linkname)) {
        ectx->extract_err = UTILITY_ERROR_INVALID_INPUT;
        return UTILITY_MATTER_ERR_BOUNDARY;
    }

    rel = entry->path;
    while (rel[0] == '.' && rel[1] == '/') rel += 2;
    while (*rel == '/') rel++;
    if (*rel == '\0' || strcmp(rel, ".") == 0) {
        return UTILITY_MATTER_OK;
    }

    full[0] = '\0';
    if (rpm_append_str(full, sizeof(full), &pos, ectx->target_root) != 0) {
        ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
        return UTILITY_MATTER_ERR_LIMIT;
    }
    if (pos > 0 && full[pos - 1] != '/') {
        if (rpm_append_str(full, sizeof(full), &pos, "/") != 0) {
            ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
            return UTILITY_MATTER_ERR_LIMIT;
        }
    }
    if (rpm_append_str(full, sizeof(full), &pos, rel) != 0) {
        ectx->extract_err = UTILITY_ERROR_BUFFER_OVERFLOW;
        return UTILITY_MATTER_ERR_LIMIT;
    }

    fmode = (mode_t)(entry->hdr.mode & 07777UL);

    if (entry->type == UTILITY_ENTRY_DIR) {
        if (utility_tri_pkg_mkdir_p(full, fmode ? fmode : 0755) != UTILITY_SUCCESS) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_SYMLINK) {
        if (rpm_ensure_parent_dir(full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        (void)unlink(full);
        if (symlink(entry->linkname, full) != 0) {
            ectx->extract_err = UTILITY_ERROR;
            return UTILITY_MATTER_ERR_IO;
        }
        return UTILITY_MATTER_OK;
    }

    if (entry->type == UTILITY_ENTRY_REG) {
        /*
         * Guardrail #2: SVR4 newc/crc CPIO hardlinks (nlink > 1) carry filesize == 0
         * on earlier entries and deliver the real payload bytes on the final shared-ino
         * entry (or vice-versa). Track (devmajor, devminor, ino) so hardlinked binaries
         * NEVER extract as 0-byte files!
         */
        if (entry->hdr.nlink > 1UL && entry->hdr.filesize == 0UL) {
            const char *carrier = rpm_hlink_find_carrier(
                &ectx->hlinks,
                entry->hdr.devmajor,
                entry->hdr.devminor,
                entry->hdr.ino
            );
            if (carrier) {
                if (rpm_ensure_parent_dir(full) != 0) {
                    ectx->extract_err = UTILITY_ERROR;
                    return UTILITY_MATTER_ERR_IO;
                }
                (void)unlink(full);
                if (link(carrier, full) != 0) {
                    ectx->extract_err = UTILITY_ERROR;
                    return UTILITY_MATTER_ERR_IO;
                }
                if (rpm_hlink_add(&ectx->hlinks, entry->hdr.devmajor, entry->hdr.devminor,
                                  entry->hdr.ino, fmode, full, 1, 0) != 0) {
                    ectx->extract_err = UTILITY_ERROR_MEMORY_ALLOCATION;
                    return UTILITY_MATTER_ERR_NOMEM;
                }
            } else {
                /* Defer materialization until the shared-ino payload entry arrives */
                if (rpm_hlink_add(&ectx->hlinks, entry->hdr.devmajor, entry->hdr.devminor,
                                  entry->hdr.ino, fmode, full, 0, 0) != 0) {
                    ectx->extract_err = UTILITY_ERROR_MEMORY_ALLOCATION;
                    return UTILITY_MATTER_ERR_NOMEM;
                }
            }
            return UTILITY_MATTER_OK;
        }

        /* Regular file with payload (or standalone 0-byte file with nlink <= 1) */
        {
            utility_matter_status_t st = rpm_write_stream_file(
                full, fmode, payload_stream, entry->hdr.filesize
            );
            if (st != UTILITY_MATTER_OK) {
                ectx->extract_err = UTILITY_ERROR;
                return st;
            }
        }

        if (entry->hdr.nlink > 1UL) {
            size_t i;
            if (rpm_hlink_add(&ectx->hlinks, entry->hdr.devmajor, entry->hdr.devminor,
                              entry->hdr.ino, fmode, full, 1, 1) != 0) {
                ectx->extract_err = UTILITY_ERROR_MEMORY_ALLOCATION;
                return UTILITY_MATTER_ERR_NOMEM;
            }
            /* Materialize all earlier deferred siblings sharing this (dev, ino) */
            for (i = 0; i < ectx->hlinks.count; i++) {
                rpm_hlink_item_t *it = &ectx->hlinks.items[i];
                if (!it->resolved &&
                    it->devmajor == entry->hdr.devmajor &&
                    it->devminor == entry->hdr.devminor &&
                    it->ino == entry->hdr.ino) {
                    if (rpm_ensure_parent_dir(it->full_path) != 0) {
                        ectx->extract_err = UTILITY_ERROR;
                        return UTILITY_MATTER_ERR_IO;
                    }
                    (void)unlink(it->full_path);
                    if (link(full, it->full_path) != 0) {
                        ectx->extract_err = UTILITY_ERROR;
                        return UTILITY_MATTER_ERR_IO;
                    }
                    it->resolved = 1;
                }
            }
        }
    }

    return UTILITY_MATTER_OK;
}

static utility_error_t rpm_finalize_empty_hlinks(rpm_extract_ctx_t *ectx) {
    size_t i;
    size_t j;

    for (i = 0; i < ectx->hlinks.count; i++) {
        rpm_hlink_item_t *it = &ectx->hlinks.items[i];
        if (it->resolved) {
            continue;
        }
        /* Genuinely 0-byte hardlink group: create first file, hardlink remaining siblings */
        if (rpm_write_stream_file(it->full_path, it->mode, NULL, 0UL) != UTILITY_MATTER_OK) {
            return UTILITY_ERROR;
        }
        it->resolved = 1;
        it->carrier = 1;

        for (j = i + 1; j < ectx->hlinks.count; j++) {
            rpm_hlink_item_t *sib = &ectx->hlinks.items[j];
            if (!sib->resolved &&
                sib->devmajor == it->devmajor &&
                sib->devminor == it->devminor &&
                sib->ino == it->ino) {
                if (rpm_ensure_parent_dir(sib->full_path) != 0) {
                    return UTILITY_ERROR;
                }
                (void)unlink(sib->full_path);
                if (link(it->full_path, sib->full_path) != 0) {
                    return UTILITY_ERROR;
                }
                sib->resolved = 1;
            }
        }
    }
    return UTILITY_SUCCESS;
}

static utility_matter_status_t rpm_run_cpio_pass(
    const char *pkg_path,
    const rpm_parsed_meta_t *meta,
    utility_cpio_entry_cb cb,
    void *cb_ctx
) {
    int fd;
    utility_stream_t raw_s;
    utility_stream_t dec_s;
    utility_raw_fd_ctx_t fd_ctx;
    utility_flux_opts_t fopts;
    utility_cpio_opts_t copts;
    utility_matter_status_t st;

    fd = open(pkg_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_MATTER_ERR_IO;
    }
    if (lseek(fd, (off_t)meta->payload_offset, SEEK_SET) != (off_t)meta->payload_offset) {
        close(fd);
        return UTILITY_MATTER_ERR_CORRUPT;
    }

    utility_rawmatter_init_fd_stream(&raw_s, &fd_ctx, fd, 1, 0);

    memset(&copts, 0, sizeof(copts));
    copts.max_entry_bytes = (uint64_t)(128UL * 1024UL * 1024UL);
    copts.max_total_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    copts.strip_leading_dot = 1;

    if (meta->codec_fmt == UTILITY_FMT_RAW) {
        st = utility_cpio_iterate(&raw_s, &copts, cb, cb_ctx);
        utility_rawmatter_close(&raw_s);
        return st;
    }

    fopts.fmt = meta->codec_fmt;
    fopts.max_out_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
    st = utility_fluxmatter_open_decompress(&raw_s, &fopts, &dec_s);
    if (st != UTILITY_MATTER_OK) {
        utility_rawmatter_close(&raw_s);
        return st;
    }
    st = utility_cpio_iterate(&dec_s, &copts, cb, cb_ctx);
    utility_rawmatter_close(&dec_s);
    utility_rawmatter_close(&raw_s);
    return st;
}

static utility_error_t rpm_verify_payload_sha256(
    const char *pkg_path,
    const rpm_parsed_meta_t *meta
) {
    unsigned char io_buf[8192];
    unsigned char digest[32];
    char actual_hex[65];

    if (!pkg_path || !meta) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    /* 1. Verify RPMTAG_PAYLOADSHA256 (5092): compressed payload stream from payload_offset..EOF */
    if (meta->sig_info.payload_sha256[0] != '\0') {
        utility_sha256_ctx_t sctx;
        int fd = open(pkg_path, O_RDONLY);
        if (fd < 0) {
            return UTILITY_ERROR;
        }
        if (lseek(fd, (off_t)meta->payload_offset, SEEK_SET) != (off_t)meta->payload_offset) {
            close(fd);
            return UTILITY_ERR_TRUNCATED;
        }
        utility_sha256_init(&sctx);
        for (;;) {
            ssize_t n = read(fd, io_buf, sizeof(io_buf));
            if (n < 0) {
                if (errno == EINTR) continue;
                close(fd);
                return UTILITY_ERROR;
            }
            if (n == 0) break;
            utility_sha256_update(&sctx, io_buf, (size_t)n);
        }
        close(fd);
        utility_sha256_final(&sctx, digest);
        utility_digest_to_hex(digest, sizeof(digest), actual_hex);
        if (!rpm_hex_eq_ci(actual_hex, meta->sig_info.payload_sha256)) {
            return UTILITY_ERR_CHECKSUM;
        }
    }

    /* 2. Verify RPMTAG_PAYLOADSHA256ALT (5097): uncompressed CPIO payload stream */
    if (meta->sig_info.payload_sha256_alt[0] != '\0') {
        utility_sha256_ctx_t sctx;
        utility_stream_t raw_s;
        utility_stream_t dec_s;
        utility_raw_fd_ctx_t fd_ctx;
        utility_stream_t *src_s;
        utility_matter_status_t st;
        int fd = open(pkg_path, O_RDONLY);
        int opened_dec = 0;

        if (fd < 0) {
            return UTILITY_ERROR;
        }
        if (lseek(fd, (off_t)meta->payload_offset, SEEK_SET) != (off_t)meta->payload_offset) {
            close(fd);
            return UTILITY_ERR_TRUNCATED;
        }
        utility_rawmatter_init_fd_stream(&raw_s, &fd_ctx, fd, 1, 0);
        if (meta->codec_fmt == UTILITY_FMT_RAW) {
            src_s = &raw_s;
        } else {
            utility_flux_opts_t fopts;
            fopts.fmt = meta->codec_fmt;
            fopts.max_out_bytes = (uint64_t)(256UL * 1024UL * 1024UL);
            st = utility_fluxmatter_open_decompress(&raw_s, &fopts, &dec_s);
            if (st != UTILITY_MATTER_OK) {
                utility_rawmatter_close(&raw_s);
                return UTILITY_ERR_PROTOCOL;
            }
            opened_dec = 1;
            src_s = &dec_s;
        }

        utility_sha256_init(&sctx);
        for (;;) {
            size_t got = 0;
            st = utility_rawmatter_read(src_s, io_buf, sizeof(io_buf), &got);
            if (st != UTILITY_MATTER_OK) {
                if (opened_dec) utility_rawmatter_close(&dec_s);
                utility_rawmatter_close(&raw_s);
                return UTILITY_ERR_PROTOCOL;
            }
            if (got == 0) break;
            utility_sha256_update(&sctx, io_buf, got);
        }
        if (opened_dec) utility_rawmatter_close(&dec_s);
        utility_rawmatter_close(&raw_s);

        utility_sha256_final(&sctx, digest);
        utility_digest_to_hex(digest, sizeof(digest), actual_hex);
        if (!rpm_hex_eq_ci(actual_hex, meta->sig_info.payload_sha256_alt)) {
            return UTILITY_ERR_CHECKSUM;
        }
    }

    return UTILITY_SUCCESS;
}

static utility_error_t rpm_install_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_path,
    const char *expected_sha256,
    const char *expected_arch
) {
    int is_live_root = 0;
    const char *eff_arch;
    const char *pkg_norm_arch;
    utility_repo_paths_t paths;
    rpm_parsed_meta_t meta;
    rpm_audit_ctx_t actx;
    rpm_extract_ctx_t ectx;
    utility_matter_status_t mst;
    utility_error_t rc;
    int fd;
    char ctrl_dir[UTILITY_CFG_PATH_MAX];
    char manifest_path[UTILITY_CFG_PATH_MAX];

    if (!cfg || !pkg_path) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    /* GATE 1: Hard Live-Root "/" Double-Latch */
    rc = utility_tri_cfg_check_live_root(cfg, &is_live_root);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    (void)is_live_root;

    /* GATE 2: Parse RPM Lead + Dynamic Sig Skip + Immutable Header + Arch Check */
    eff_arch = utility_tri_pkg_norm_arch(
        (expected_arch && expected_arch[0] != '\0') ? expected_arch : cfg->arch
    );

    fd = open(pkg_path, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    rc = rpm_parse_metadata_fd(fd, &meta);
    close(fd);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    /* Optional OpenPGP / Signature Verification Seam (Layer 2 crypto hook) */
    if (s_rpm_hooks_active && s_rpm_hooks.verify_sig) {
        rc = s_rpm_hooks.verify_sig(pkg_path, &meta.sig_info, s_rpm_hooks.verify_sig_ctx);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }

    pkg_norm_arch = utility_tri_pkg_norm_arch(meta.arch);
    if (meta.arch[0] != '\0' && strcmp(pkg_norm_arch, "all") != 0 &&
        strcmp(pkg_norm_arch, eff_arch) != 0) {
        return UTILITY_ERR_ARCH_MISMATCH;
    }

    /* GATE 3A: Header-only payload SHA-256 verification (RPMTAG_PAYLOADSHA256 / ALT) */
    if (meta.sig_info.payload_sha256[0] != '\0' ||
        meta.sig_info.payload_sha256_alt[0] != '\0') {
        rc = rpm_verify_payload_sha256(pkg_path, &meta);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }

    /* GATE 3B: Full-Stream SHA-256 Verification when expected_sha256 is supplied */
    if (expected_sha256 && expected_sha256[0] != '\0') {
        utility_sha256_sink_t hs;
        utility_stream_t in_s;
        utility_raw_fd_ctx_t fd_ctx;

        fd = open(pkg_path, O_RDONLY);
        if (fd < 0) {
            return UTILITY_ERROR;
        }
        utility_sha256_sink_init(&hs, NULL, NULL, expected_sha256);
        utility_rawmatter_init_fd_stream(&in_s, &fd_ctx, fd, 1, 0);
        rc = utility_stream_pump_to_sink(&in_s, utility_sha256_sink_write, &hs, NULL);
        utility_rawmatter_close(&in_s);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }

    /* GATE 4A: ZERO-DISK-TOUCH In-Memory CPIO Audit (Jail + Hardlinks + ELF ArchGate) */
    memset(&actx, 0, sizeof(actx));
    actx.expected_arch = eff_arch;
    /* noarch packages ("all") must reject native ELF binaries just like Debian all */
    actx.effective_elf_arch = (strcmp(pkg_norm_arch, "all") == 0) ? "all" : eff_arch;
    actx.audit_err = UTILITY_SUCCESS;

    mst = rpm_run_cpio_pass(pkg_path, &meta, rpm_audit_cpio_cb, &actx);
    if (actx.audit_err != UTILITY_SUCCESS) {
        rc = actx.audit_err;
        rpm_audit_free(&actx);
        return rc;
    }
    if (mst != UTILITY_MATTER_OK) {
        rpm_audit_free(&actx);
        return UTILITY_ERR_PROTOCOL;
    }

    /* Optional Layer 2 policy seam before committing files to target_root */
    if (s_rpm_hooks_active && s_rpm_hooks.policy_hook) {
        rc = s_rpm_hooks.policy_hook(meta.name, "pre-install", meta.evr, s_rpm_hooks.policy_ctx);
        if (rc != UTILITY_SUCCESS) {
            rpm_audit_free(&actx);
            return rc;
        }
    }

    /* GATE 4B: 100% Verified -> Jailed CPIO Extraction + Hardlinks + FHS/ld + Binary DB */
    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        rpm_audit_free(&actx);
        return rc;
    }
    rc = utility_tri_pkg_mkdir_p(cfg->target_root, 0755);
    if (rc != UTILITY_SUCCESS) {
        rpm_audit_free(&actx);
        return rc;
    }

    memset(&ectx, 0, sizeof(ectx));
    ectx.target_root = cfg->target_root;
    ectx.extract_err = UTILITY_SUCCESS;

    mst = rpm_run_cpio_pass(pkg_path, &meta, rpm_extract_cpio_cb, &ectx);
    if (mst == UTILITY_MATTER_OK && ectx.extract_err == UTILITY_SUCCESS) {
        rc = rpm_finalize_empty_hlinks(&ectx);
    } else {
        rc = (ectx.extract_err != UTILITY_SUCCESS) ? ectx.extract_err : UTILITY_ERROR;
    }
    rpm_hlink_free(&ectx.hlinks);

    if (rc != UTILITY_SUCCESS) {
        rpm_audit_free(&actx);
        return rc;
    }

    /* Reconcile FHS & dynamic linker symlinks inside target sysroot */
    (void)utility_tri_pkg_reconcile_fhs_ld(cfg->target_root, eff_arch);

    /* Persist files.list manifest and installed_pkg.bin + installed_autocomplete.bin */
    ctrl_dir[0] = '\0';
    manifest_path[0] = '\0';
    if (meta.name[0] != '\0' && strstr(meta.name, "..") == NULL &&
        strchr(meta.name, '/') == NULL) {
        size_t pos = 0;
        if (rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, paths.installed_dir) == 0 &&
            rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, "/") == 0 &&
            rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, meta.name) == 0) {
            (void)utility_tri_pkg_mkdir_p(ctrl_dir, 0755);
        } else {
            ctrl_dir[0] = '\0';
        }
    }

    if (ctrl_dir[0] != '\0') {
        size_t mpos = 0;
        size_t i;
        FILE *mfp;
        utility_installed_record_t irec;

        if (rpm_append_str(manifest_path, sizeof(manifest_path), &mpos, ctrl_dir) == 0 &&
            rpm_append_str(manifest_path, sizeof(manifest_path), &mpos, "/files.list") == 0) {
            mfp = fopen(manifest_path, "w");
            if (mfp) {
                for (i = 0; i < actx.manifest_count; i++) {
                    fprintf(mfp, "%c %s\n",
                            actx.manifest[i].is_dir ? 'D' : 'F',
                            actx.manifest[i].path);
                }
                fclose(mfp);
            }
        }

        /* Save human-readable metadata summary alongside files.list */
        {
            char meta_path[UTILITY_CFG_PATH_MAX];
            size_t tpos = 0;
            meta_path[0] = '\0';
            if (rpm_append_str(meta_path, sizeof(meta_path), &tpos, ctrl_dir) == 0 &&
                rpm_append_str(meta_path, sizeof(meta_path), &tpos, "/rpm.meta") == 0) {
                FILE *tfp = fopen(meta_path, "w");
                if (tfp) {
                    fprintf(tfp, "Name: %s\nVersion: %s\nArch: %s\n",
                            meta.name, meta.evr, meta.arch[0] ? meta.arch : eff_arch);
                    fclose(tfp);
                }
            }
        }

        memset(&irec, 0, sizeof(irec));
        rpm_copy_field(irec.name, sizeof(irec.name), meta.name);
        rpm_copy_field(irec.version, sizeof(irec.version), meta.evr[0] ? meta.evr : "0");
        rpm_copy_field(irec.arch, sizeof(irec.arch), meta.arch[0] ? meta.arch : eff_arch);
        rpm_copy_field(irec.manifest, sizeof(irec.manifest), manifest_path);
        irec.install_time = (uint64_t)time(NULL);
        irec.file_count = (uint32_t)actx.manifest_count;
        irec.flags = 0U;

        rc = utility_tri_pkg_record_installed(&paths, &irec);
        if (rc == UTILITY_SUCCESS && s_rpm_hooks_active && s_rpm_hooks.policy_hook) {
            (void)s_rpm_hooks.policy_hook(meta.name, "post-install", meta.evr, s_rpm_hooks.policy_ctx);
        }
        rpm_audit_free(&actx);
        return rc;
    }

    rpm_audit_free(&actx);
    return UTILITY_SUCCESS;
}

/* ============================================================================
 * 5. LIFO Manifest Uninstall Primitive (rpm_remove_primitive)
 * ========================================================================== */

static utility_error_t rpm_remove_primitive(
    const utility_tri_cfg_t *cfg,
    const char *pkg_name
) {
    int is_live_root = 0;
    utility_repo_paths_t paths;
    utility_installed_record_t irec;
    char ctrl_dir[UTILITY_CFG_PATH_MAX];
    char manifest_path[UTILITY_CFG_PATH_MAX];
    char meta_path[UTILITY_CFG_PATH_MAX];
    char line[UTILITY_CFG_PATH_MAX + 16];
    char **file_entries = NULL;
    char **dir_entries = NULL;
    size_t file_count = 0;
    size_t dir_count = 0;
    size_t file_cap = 0;
    size_t dir_cap = 0;
    size_t i;
    FILE *fp;
    utility_error_t rc;

    if (!cfg || !pkg_name || pkg_name[0] == '\0') {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (strchr(pkg_name, '/') != NULL || strstr(pkg_name, "..") != NULL) {
        return UTILITY_ERROR_INVALID_INPUT;
    }

    /* GATE 1: Hard Live-Root "/" Double-Latch */
    rc = utility_tri_cfg_check_live_root(cfg, &is_live_root);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    /* Verify package is recorded in installed_pkg.bin */
    rc = utility_installed_pkg_lookup(paths.installed_pkg_bin, pkg_name, &irec);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    if (s_rpm_hooks_active && s_rpm_hooks.policy_hook) {
        rc = s_rpm_hooks.policy_hook(pkg_name, "pre-remove", irec.version, s_rpm_hooks.policy_ctx);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }

    {
        size_t pos = 0;
        ctrl_dir[0] = '\0';
        if (rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, paths.installed_dir) != 0 ||
            rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, "/") != 0 ||
            rpm_append_str(ctrl_dir, sizeof(ctrl_dir), &pos, pkg_name) != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        pos = 0;
        manifest_path[0] = '\0';
        if (rpm_append_str(manifest_path, sizeof(manifest_path), &pos, ctrl_dir) != 0 ||
            rpm_append_str(manifest_path, sizeof(manifest_path), &pos, "/files.list") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
        pos = 0;
        meta_path[0] = '\0';
        if (rpm_append_str(meta_path, sizeof(meta_path), &pos, ctrl_dir) != 0 ||
            rpm_append_str(meta_path, sizeof(meta_path), &pos, "/rpm.meta") != 0) {
            return UTILITY_ERROR_BUFFER_OVERFLOW;
        }
    }

    fp = fopen(manifest_path, "r");
    if (fp) {
        while (fgets(line, (int)sizeof(line), fp) != NULL) {
            size_t len = strlen(line);
            int is_dir;
            const char *rel;
            char *dup;

            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                line[--len] = '\0';
            }
            if (len < 3 || (line[0] != 'F' && line[0] != 'D') || line[1] != ' ') {
                continue;
            }
            is_dir = (line[0] == 'D') ? 1 : 0;
            rel = line + 2;
            if (!rpm_path_is_jailed(rel, NULL) || rel[0] == '/') {
                continue;
            }
            dup = (char *)malloc(strlen(rel) + 1U);
            if (!dup) continue;
            strcpy(dup, rel);

            if (is_dir) {
                if (dir_count == dir_cap) {
                    size_t ncap = (dir_cap == 0) ? 16U : (dir_cap * 2U);
                    char **nd = (char **)realloc(dir_entries, ncap * sizeof(char *));
                    if (!nd) { free(dup); continue; }
                    dir_entries = nd;
                    dir_cap = ncap;
                }
                dir_entries[dir_count++] = dup;
            } else {
                if (file_count == file_cap) {
                    size_t ncap = (file_cap == 0) ? 32U : (file_cap * 2U);
                    char **nf = (char **)realloc(file_entries, ncap * sizeof(char *));
                    if (!nf) { free(dup); continue; }
                    file_entries = nf;
                    file_cap = ncap;
                }
                file_entries[file_count++] = dup;
            }
        }
        fclose(fp);
    }

    /* LIFO unlink files, hardlinks, and symlinks */
    for (i = file_count; i > 0; i--) {
        char full[UTILITY_CFG_PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (rpm_append_str(full, sizeof(full), &pos, cfg->target_root) == 0) {
            if (pos > 0 && full[pos - 1] != '/') {
                (void)rpm_append_str(full, sizeof(full), &pos, "/");
            }
            if (rpm_append_str(full, sizeof(full), &pos, file_entries[i - 1]) == 0) {
                (void)unlink(full);
            }
        }
        free(file_entries[i - 1]);
    }
    free(file_entries);

    /* LIFO rmdir directories (only empty dirs; shared FHS dirs stay intact) */
    for (i = dir_count; i > 0; i--) {
        char full[UTILITY_CFG_PATH_MAX];
        size_t pos = 0;
        full[0] = '\0';
        if (rpm_append_str(full, sizeof(full), &pos, cfg->target_root) == 0) {
            if (pos > 0 && full[pos - 1] != '/') {
                (void)rpm_append_str(full, sizeof(full), &pos, "/");
            }
            if (rpm_append_str(full, sizeof(full), &pos, dir_entries[i - 1]) == 0) {
                (void)rmdir(full);
            }
        }
        free(dir_entries[i - 1]);
    }
    free(dir_entries);

    (void)unlink(manifest_path);
    (void)unlink(meta_path);
    (void)rmdir(ctrl_dir);

    rc = utility_tri_pkg_remove_installed(&paths, pkg_name);
    if (rc == UTILITY_SUCCESS && s_rpm_hooks_active && s_rpm_hooks.policy_hook) {
        (void)s_rpm_hooks.policy_hook(pkg_name, "post-remove", irec.version, s_rpm_hooks.policy_ctx);
    }
    return rc;
}

/* Read-only host RPM installed-package sync into target root hybrid binary DB */
static utility_error_t rpm_sync_host(
    const utility_tri_cfg_t *cfg,
    uint32_t *out_pkg_count
) {
    utility_repo_paths_t paths;
    utility_installed_record_t *recs = NULL;
    size_t count = 0;
    size_t cap = 0;
    FILE *fp;
    char line[1024];
    utility_error_t rc;

    if (out_pkg_count) *out_pkg_count = 0U;
    if (!cfg) {
        return UTILITY_ERROR_NULL_POINTER;
    }

    rc = utility_tri_cfg_resolve_paths(cfg, UTILITY_DISTRO_FEDORA, &paths);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    /* Strictly read-only query of host RPM registry (never mutates /var/lib/rpm) */
    fp = popen("rpm -qa --qf '%{NAME}|%{VERSION}|%{RELEASE}|%{ARCH}\\n' 2>/dev/null", "r");
    if (fp) {
        uint64_t now_ts = (uint64_t)time(NULL);
        while (fgets(line, (int)sizeof(line), fp) != NULL) {
            char *name;
            char *ver;
            char *rel;
            char *arch;
            size_t len;
            utility_installed_record_t irec;

            len = strlen(line);
            while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
                line[--len] = '\0';
            }
            if (line[0] == '\0') continue;

            name = line;
            ver = strchr(name, '|');
            if (!ver) continue;
            *ver++ = '\0';
            rel = strchr(ver, '|');
            if (!rel) continue;
            *rel++ = '\0';
            arch = strchr(rel, '|');
            if (!arch) continue;
            *arch++ = '\0';
            if (name[0] == '\0') continue;

            memset(&irec, 0, sizeof(irec));
            rpm_copy_field(irec.name, sizeof(irec.name), name);
            {
                size_t vpos = 0;
                irec.version[0] = '\0';
                (void)rpm_append_str(irec.version, sizeof(irec.version), &vpos, ver[0] ? ver : "0");
                if (rel[0] != '\0') {
                    (void)rpm_append_str(irec.version, sizeof(irec.version), &vpos, "-");
                    (void)rpm_append_str(irec.version, sizeof(irec.version), &vpos, rel);
                }
            }
            rpm_copy_field(irec.arch, sizeof(irec.arch), arch[0] ? arch : cfg->arch);
            irec.install_time = now_ts;
            irec.file_count = 0U;
            irec.flags = 1U; /* Imported read-only from host */

            if (count == cap) {
                size_t ncap = (cap == 0) ? 256U : (cap * 2U);
                utility_installed_record_t *nr = (utility_installed_record_t *)realloc(
                    recs, ncap * sizeof(utility_installed_record_t)
                );
                if (!nr) {
                    free(recs);
                    pclose(fp);
                    return UTILITY_ERROR_MEMORY_ALLOCATION;
                }
                recs = nr;
                cap = ncap;
            }
            recs[count++] = irec;
        }
        pclose(fp);
    }

    rc = utility_tri_pkg_record_installed_batch(&paths, recs, count);
    free(recs);
    if (rc == UTILITY_SUCCESS && out_pkg_count) {
        *out_pkg_count = (uint32_t)count;
    }
    return rc;
}

const utility_tri_repo_ops_t g_utility_tri_rpm_ops = {
    UTILITY_DISTRO_FEDORA,
    "fedora-rpm",
    rpm_sync_index,
    rpm_index_from_file,
    rpm_build_download_jobs,
    rpm_install_primitive,
    rpm_remove_primitive,
    rpm_sync_host
};

/* --- Public Inspect & Extract Wrappers --- */

utility_error_t utility_tri_pkg_rpm_inspect_ex(
    const char *filepath,
    utility_rpm_sig_info_t *out_info,
    int verify_payload
) {
    rpm_parsed_meta_t meta;
    int fd;
    utility_error_t rc;

    if (!filepath) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    rc = rpm_parse_metadata_fd(fd, &meta);
    close(fd);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }
    if (verify_payload &&
        (meta.sig_info.payload_sha256[0] != '\0' ||
         meta.sig_info.payload_sha256_alt[0] != '\0')) {
        rc = rpm_verify_payload_sha256(filepath, &meta);
        if (rc != UTILITY_SUCCESS) {
            return rc;
        }
    }
    if (out_info) {
        *out_info = meta.sig_info;
    }
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_rpm_inspect(const char *filepath) {
    rpm_parsed_meta_t meta;
    int fd;
    utility_error_t rc;

    if (!filepath) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        return UTILITY_ERROR;
    }
    rc = rpm_parse_metadata_fd(fd, &meta);
    close(fd);
    if (rc != UTILITY_SUCCESS) {
        return rc;
    }

    printf("RPM Package : %s\n", meta.name);
    printf("EVR         : %s\n", meta.evr);
    printf("Arch        : %s\n", meta.arch[0] ? meta.arch : "unknown");
    printf("Payload     : %s (%s)\n",
           meta.payload_format[0] ? meta.payload_format : "cpio",
           meta.payload_compressor[0] ? meta.payload_compressor : "magic-detected");
    return UTILITY_SUCCESS;
}

utility_error_t utility_tri_pkg_rpm_extract(const char *filepath, const char *dest_dir) {
    utility_tri_cfg_t cfg;
    if (!filepath || !dest_dir) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    utility_tri_cfg_init(&cfg);
    if (utility_tri_cfg_set_kv(&cfg, "target_root", dest_dir, NULL) != UTILITY_SUCCESS) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    return rpm_install_primitive(&cfg, filepath, NULL, NULL);
}
