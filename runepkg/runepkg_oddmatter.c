/******************************************************************************
- Filename:    runepkg_oddmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 parser for GNU longname/longlink (L/K) and POSIX PAX (x/g) tar headers
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <ctype.h>
#include <string.h>

#include "runepkg_oddmatter.h"

void runepkg_oddmatter_init(runepkg_oddmatter_state_t *state) {
    if (!state) {
        return;
    }
    memset(state, 0, sizeof(*state));
}

static int odd_parse_u64(const char *s, size_t len, uint64_t *out_val) {
    size_t i;
    uint64_t v = 0;

    if (!s || len == 0 || !out_val) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return -1;
        }
        if (v > ((uint64_t)-1) / 10U) {
            return -1;
        }
        v = v * 10U + (uint64_t)(s[i] - '0');
    }
    *out_val = v;
    return 0;
}

static int odd_parse_pax_mtime(const char *s, size_t len, long *out_sec, long *out_nsec) {
    size_t i = 0;
    int neg = 0;
    uint64_t sec_u = 0;
    long nsec = 0;

    if (!s || len == 0 || !out_sec || !out_nsec) {
        return -1;
    }
    if (s[0] == '-') {
        neg = 1;
        i = 1;
    }
    if (i >= len || !isdigit((unsigned char)s[i])) {
        return -1;
    }
    while (i < len && isdigit((unsigned char)s[i])) {
        sec_u = sec_u * 10U + (uint64_t)(s[i] - '0');
        i++;
    }
    if (i < len && s[i] == '.') {
        long mult = 100000000L;
        i++;
        while (i < len && isdigit((unsigned char)s[i])) {
            if (mult > 0) {
                nsec += (long)(s[i] - '0') * mult;
                mult /= 10L;
            }
            i++;
        }
    }
    *out_sec  = neg ? -(long)sec_u : (long)sec_u;
    *out_nsec = nsec;
    return 0;
}

runepkg_matter_status_t runepkg_oddmatter_parse_pax(
    runepkg_oddmatter_state_t *state,
    int                        is_global,
    const unsigned char       *buf,
    size_t                     len
) {
    runepkg_odd_overrides_t *ov;
    size_t pos = 0;

    if (!state || (!buf && len > 0)) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }
    ov = is_global ? &state->global_ov : &state->next_ov;

    while (pos < len) {
        size_t rec_start = pos;
        uint64_t rec_len = 0;
        size_t sp_pos = pos;
        size_t eq_pos;
        size_t rec_end;
        const char *key;
        size_t key_len;
        const char *val;
        size_t val_len;

        while (sp_pos < len && buf[sp_pos] != ' ') {
            sp_pos++;
        }
        if (sp_pos == pos || sp_pos >= len) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }
        if (odd_parse_u64((const char *)(buf + pos), sp_pos - pos, &rec_len) != 0) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }
        if (rec_len < (uint64_t)(sp_pos - rec_start + 2) ||
            rec_len > (uint64_t)(len - rec_start)) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }

        rec_end = rec_start + (size_t)rec_len;
        if (buf[rec_end - 1] != '\n') {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }

        eq_pos = sp_pos + 1;
        while (eq_pos < rec_end - 1 && buf[eq_pos] != '=') {
            eq_pos++;
        }
        if (eq_pos >= rec_end - 1) {
            pos = rec_end;
            continue;
        }

        key     = (const char *)(buf + sp_pos + 1);
        key_len = eq_pos - (sp_pos + 1);
        val     = (const char *)(buf + eq_pos + 1);
        val_len = (rec_end - 1) - (eq_pos + 1);

        if (key_len == 4 && memcmp(key, "path", 4) == 0) {
            if (val_len >= sizeof(ov->path)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(ov->path, val, val_len);
            ov->path[val_len] = '\0';
            ov->has_path = 1;
        } else if (key_len == 8 && memcmp(key, "linkpath", 8) == 0) {
            if (val_len >= sizeof(ov->linkname)) {
                return RUNEPKG_MATTER_ERR_OVERFLOW;
            }
            memcpy(ov->linkname, val, val_len);
            ov->linkname[val_len] = '\0';
            ov->has_linkname = 1;
        } else if (key_len == 4 && memcmp(key, "size", 4) == 0) {
            uint64_t sz = 0;
            if (odd_parse_u64(val, val_len, &sz) == 0) {
                ov->size = sz;
                ov->has_size = 1;
            }
        } else if (key_len == 3 && memcmp(key, "uid", 3) == 0) {
            uint64_t u = 0;
            if (odd_parse_u64(val, val_len, &u) == 0) {
                ov->uid = (uid_t)u;
                ov->has_uid = 1;
            }
        } else if (key_len == 3 && memcmp(key, "gid", 3) == 0) {
            uint64_t g = 0;
            if (odd_parse_u64(val, val_len, &g) == 0) {
                ov->gid = (gid_t)g;
                ov->has_gid = 1;
            }
        } else if (key_len == 5 && memcmp(key, "mtime", 5) == 0) {
            long sec_v = 0;
            long nsec_v = 0;
            if (odd_parse_pax_mtime(val, val_len, &sec_v, &nsec_v) == 0) {
                ov->mtime_sec  = sec_v;
                ov->mtime_nsec = nsec_v;
                ov->has_mtime  = 1;
            }
        }

        pos = rec_end;
    }

    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_oddmatter_parse_gnu_long(
    runepkg_oddmatter_state_t *state,
    char                       typeflag,
    const unsigned char       *buf,
    size_t                     len
) {
    size_t eff_len = len;

    if (!state || (!buf && len > 0)) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    while (eff_len > 0 && buf[eff_len - 1] == '\0') {
        eff_len--;
    }

    if (typeflag == 'L') {
        if (eff_len >= sizeof(state->next_ov.path)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memcpy(state->next_ov.path, buf, eff_len);
        state->next_ov.path[eff_len] = '\0';
        state->next_ov.has_path = 1;
        return RUNEPKG_MATTER_OK;
    }

    if (typeflag == 'K') {
        if (eff_len >= sizeof(state->next_ov.linkname)) {
            return RUNEPKG_MATTER_ERR_OVERFLOW;
        }
        memcpy(state->next_ov.linkname, buf, eff_len);
        state->next_ov.linkname[eff_len] = '\0';
        state->next_ov.has_linkname = 1;
        return RUNEPKG_MATTER_OK;
    }

    return RUNEPKG_MATTER_ERR_UNSUPPORTED;
}

static void apply_one(const runepkg_odd_overrides_t *ov, runepkg_entry_t *entry) {
    if (ov->has_path) {
        strcpy(entry->path, ov->path);
    }
    if (ov->has_linkname) {
        strcpy(entry->linkname, ov->linkname);
    }
    if (ov->has_size) {
        entry->size = ov->size;
    }
    if (ov->has_uid) {
        entry->uid = ov->uid;
    }
    if (ov->has_gid) {
        entry->gid = ov->gid;
    }
    if (ov->has_mtime) {
        entry->mtime_sec  = ov->mtime_sec;
        entry->mtime_nsec = ov->mtime_nsec;
    }
}

void runepkg_oddmatter_apply_and_reset(
    runepkg_oddmatter_state_t *state,
    runepkg_entry_t           *entry
) {
    if (!state || !entry) {
        return;
    }
    apply_one(&state->global_ov, entry);
    apply_one(&state->next_ov, entry);
    memset(&state->next_ov, 0, sizeof(state->next_ov));
}
