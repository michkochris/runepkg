/******************************************************************************
- Filename:    runepkg_exomatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 .deb container orchestrator (debian-binary + control.tar* + data.tar*) with zero external binaries
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "runepkg_darkmatter.h"
#include "runepkg_exomatter.h"
#include "runepkg_fluxmatter.h"
#include "runepkg_rawmatter.h"
#include "runepkg_submatter.h"

typedef struct {
    const runepkg_deb_extract_opts_t *opts;
    int                               saw_debian_binary;
    int                               saw_control;
    int                               saw_data;
} exo_deb_ctx_t;

static runepkg_matter_status_t exo_extract_tar_member(
    const char                       *member_name,
    runepkg_stream_t                 *member_stream,
    const char                       *out_dir,
    const runepkg_deb_extract_opts_t *opts
) {
    runepkg_flux_opts_t fopts;
    runepkg_stream_t dec_stream;
    runepkg_tar_opts_t topts;
    runepkg_matter_status_t st;

    if (!out_dir || out_dir[0] == '\0') {
        return RUNEPKG_MATTER_OK;
    }

    fopts.fmt           = runepkg_fluxmatter_format_from_name(member_name);
    fopts.max_out_bytes = opts->max_total_bytes;

    st = runepkg_fluxmatter_open_decompress(member_stream, &fopts, &dec_stream);
    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }

    memset(&topts, 0, sizeof(topts));
    topts.sysroot           = opts->sysroot;
    topts.max_total_bytes   = opts->max_total_bytes;
    topts.strip_leading_dot = 1;

    st = runepkg_submatter_extract_to_dir(&dec_stream, out_dir, &topts, opts->preserve_owners);
    runepkg_rawmatter_close(&dec_stream);
    return st;
}

static runepkg_matter_status_t exo_member_cb(
    const runepkg_ar_member_t *member,
    runepkg_stream_t          *member_stream,
    void                      *user_ctx
) {
    exo_deb_ctx_t *ectx = (exo_deb_ctx_t *)user_ctx;
    runepkg_matter_status_t st;

    if (!member || !member_stream || !ectx || !ectx->opts) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    if (strcmp(member->name, "debian-binary") == 0) {
        char ver_buf[32];
        size_t got = 0;
        memset(ver_buf, 0, sizeof(ver_buf));
        st = runepkg_rawmatter_read(member_stream, ver_buf, sizeof(ver_buf) - 1, &got);
        if (st != RUNEPKG_MATTER_OK) {
            return st;
        }
        if (got < 3 || strncmp(ver_buf, "2.0", 3) != 0) {
            return RUNEPKG_MATTER_ERR_FORMAT;
        }
        ectx->saw_debian_binary = 1;
        return RUNEPKG_MATTER_OK;
    }

    if (strncmp(member->name, "control.tar", 11) == 0) {
        ectx->saw_control = 1;
        return exo_extract_tar_member(member->name, member_stream, ectx->opts->control_out_dir, ectx->opts);
    }

    if (strncmp(member->name, "data.tar", 8) == 0) {
        ectx->saw_data = 1;
        return exo_extract_tar_member(member->name, member_stream, ectx->opts->data_out_dir, ectx->opts);
    }

    /* Ignore unknown optional .deb members cleanly (darkmatter drains them) */
    return RUNEPKG_MATTER_OK;
}

runepkg_matter_status_t runepkg_exomatter_extract_deb(
    const char                       *deb_path,
    const runepkg_deb_extract_opts_t *opts
) {
    int fd;
    runepkg_stream_t in_s;
    runepkg_raw_fd_ctx_t in_ctx;
    exo_deb_ctx_t ectx;
    runepkg_matter_status_t st;

    if (!deb_path || deb_path[0] == '\0' || !opts) {
        return RUNEPKG_MATTER_ERR_INVAL;
    }

    fd = open(deb_path, O_RDONLY);
    if (fd < 0) {
        return runepkg_matter_errno_to_status(errno);
    }

    runepkg_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, 1, 0);
    memset(&ectx, 0, sizeof(ectx));
    ectx.opts = opts;

    st = runepkg_darkmatter_iterate(&in_s, exo_member_cb, &ectx);
    runepkg_rawmatter_close(&in_s);

    if (st != RUNEPKG_MATTER_OK) {
        return st;
    }
    if (!ectx.saw_debian_binary || !ectx.saw_control || !ectx.saw_data) {
        return RUNEPKG_MATTER_ERR_FORMAT;
    }
    return RUNEPKG_MATTER_OK;
}
