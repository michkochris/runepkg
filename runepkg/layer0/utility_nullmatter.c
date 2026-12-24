/******************************************************************************
- Filename:    utility_nullmatter.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Clean-room ISO C89 multi-call applet dispatcher covering all 14 replaced utilities for utility and arch-utils
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "utility_darkmatter.h"
#include "utility_digestion.h"
#include "utility_fluxmatter.h"
#include "utility_mirrormatter.h"
#include "utility_neomatter.h"
#include "utility_nullmatter.h"
#include "utility_rawmatter.h"
#include "utility_spinmatter.h"
#include "utility_submatter.h"
#include "utility_truematter.h"
#include "utility_voidmatter.h"

/* --- Filesystem & Metadata Applets (Stage 1) --- */

static int applet_mkdir(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_mkdir_opts_t opts;
    int i;
    int rc = 0;

    memset(&opts, 0, sizeof(opts));
    opts.mode = (mode_t)0755;
    opts.sysroot = ctx ? ctx->sysroot : NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0) {
            opts.parents = 1;
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            utility_matter_status_t st = utility_spinmatter_parse_octal_mode(argv[++i], &opts.mode);
            if (st != UTILITY_MATTER_OK) {
                fprintf(stderr, "mkdir: invalid mode '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "mkdir: unknown option '%s'\n", argv[i]);
            return 1;
        } else {
            break;
        }
    }

    if (i >= argc) {
        fprintf(stderr, "mkdir: missing operand\n");
        return 1;
    }

    for (; i < argc; i++) {
        utility_matter_status_t st = utility_neomatter_mkdir(&opts, argv[i]);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "mkdir: cannot create '%s': %s\n", argv[i], utility_matter_strerror(st));
            rc = 1;
        }
    }
    return rc;
}

static int applet_rm(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_rm_opts_t opts;
    int i;
    int rc = 0;

    memset(&opts, 0, sizeof(opts));
    opts.sysroot = ctx ? ctx->sysroot : NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'r' || *p == 'R') {
                    opts.recursive = 1;
                } else if (*p == 'f') {
                    opts.force = 1;
                } else {
                    fprintf(stderr, "rm: unknown option '-%c'\n", *p);
                    return 1;
                }
            }
        } else {
            break;
        }
    }

    if (i >= argc) {
        if (opts.force) {
            return 0;
        }
        fprintf(stderr, "rm: missing operand\n");
        return 1;
    }

    for (; i < argc; i++) {
        utility_matter_status_t st = utility_voidmatter_remove(&opts, argv[i]);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "rm: cannot remove '%s': %s\n", argv[i], utility_matter_strerror(st));
            rc = 1;
        }
    }
    return rc;
}

static int applet_cp(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_cp_opts_t opts;
    int i;
    utility_matter_status_t st;

    memset(&opts, 0, sizeof(opts));
    opts.atomic    = 1;
    opts.sysroot   = ctx ? ctx->sysroot : NULL;
    opts.max_bytes = ctx ? ctx->max_bytes : 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'a') {
                    opts.recursive = 1;
                    opts.preserve  = 1;
                    opts.force     = 1;
                } else if (*p == 'r' || *p == 'R') {
                    opts.recursive = 1;
                } else if (*p == 'p') {
                    opts.preserve  = 1;
                } else if (*p == 'f') {
                    opts.force     = 1;
                } else {
                    fprintf(stderr, "cp: unknown option '-%c'\n", *p);
                    return 1;
                }
            }
        } else {
            break;
        }
    }

    if (argc - i != 2) {
        fprintf(stderr, "cp: usage: cp [-a|-r|-p|-f] <src> <dst>\n");
        return 1;
    }

    st = utility_neomatter_copy_tree(&opts, argv[i], argv[i + 1]);
    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "cp: '%s' -> '%s': %s\n", argv[i], argv[i + 1], utility_matter_strerror(st));
        return 1;
    }
    return 0;
}

static int applet_ln(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_ln_opts_t opts;
    int i;
    utility_matter_status_t st;

    memset(&opts, 0, sizeof(opts));
    opts.sysroot = ctx ? ctx->sysroot : NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 's') {
                    opts.symbolic = 1;
                } else if (*p == 'f') {
                    opts.force = 1;
                } else if (*p == 'n') {
                    (void)0;
                } else {
                    fprintf(stderr, "ln: unknown option '-%c'\n", *p);
                    return 1;
                }
            }
        } else {
            break;
        }
    }

    if (argc - i != 2) {
        fprintf(stderr, "ln: usage: ln [-s] [-f] <target> <link_name>\n");
        return 1;
    }

    st = utility_mirrormatter_link(&opts, argv[i], argv[i + 1]);
    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "ln: '%s' -> '%s': %s\n", argv[i + 1], argv[i], utility_matter_strerror(st));
        return 1;
    }
    return 0;
}

static int applet_chmod(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_chmod_opts_t opts;
    int i;
    int rc = 0;
    utility_matter_status_t st;

    if (argc < 3) {
        fprintf(stderr, "chmod: usage: chmod <octal_mode> <path>...\n");
        return 1;
    }

    memset(&opts, 0, sizeof(opts));
    opts.sysroot = ctx ? ctx->sysroot : NULL;
    st = utility_spinmatter_parse_octal_mode(argv[1], &opts.mode);
    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "chmod: invalid octal mode '%s'\n", argv[1]);
        return 1;
    }

    for (i = 2; i < argc; i++) {
        st = utility_spinmatter_chmod(&opts, argv[i]);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "chmod: '%s': %s\n", argv[i], utility_matter_strerror(st));
            rc = 1;
        }
    }
    return rc;
}

static int applet_chown(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_chown_opts_t opts;
    int i = 1;
    int rc = 0;
    utility_matter_status_t st;

    memset(&opts, 0, sizeof(opts));
    opts.no_deref = 1;
    opts.sysroot = ctx ? ctx->sysroot : NULL;

    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "-h") == 0) {
            opts.no_deref = 1;
            i++;
        } else if (strcmp(argv[i], "-H") == 0) {
            opts.no_deref = 0;
            i++;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            fprintf(stderr, "chown: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (argc - i < 2) {
        fprintf(stderr, "chown: usage: chown [-h] <uid[:gid]> <path>...\n");
        return 1;
    }

    st = utility_spinmatter_parse_uid_gid(argv[i], &opts.uid, &opts.gid);
    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "chown: invalid numeric owner '%s'\n", argv[i]);
        return 1;
    }

    for (i = i + 1; i < argc; i++) {
        st = utility_spinmatter_chown(&opts, argv[i]);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "chown: '%s': %s\n", argv[i], utility_matter_strerror(st));
            rc = 1;
        }
    }
    return rc;
}

static int applet_touch(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    utility_touch_opts_t opts;
    int i;
    int rc = 0;

    memset(&opts, 0, sizeof(opts));
    opts.sysroot = ctx ? ctx->sysroot : NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) {
            opts.no_create = 1;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            long sec_val = 0;
            utility_matter_status_t st = utility_spinmatter_parse_touch_stamp(argv[++i], &sec_val);
            if (st != UTILITY_MATTER_OK) {
                fprintf(stderr, "touch: invalid timestamp '%s'\n", argv[i]);
                return 1;
            }
            opts.use_explicit = 1;
            opts.atime_sec    = sec_val;
            opts.atime_nsec   = 0;
            opts.mtime_sec    = sec_val;
            opts.mtime_nsec   = 0;
        } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            opts.ref_path = argv[++i];
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "touch: unknown option '%s'\n", argv[i]);
            return 1;
        } else {
            break;
        }
    }

    if (i >= argc) {
        fprintf(stderr, "touch: missing file operand\n");
        return 1;
    }

    for (; i < argc; i++) {
        utility_matter_status_t st = utility_spinmatter_touch(&opts, argv[i]);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "touch: '%s': %s\n", argv[i], utility_matter_strerror(st));
            rc = 1;
        }
    }
    return rc;
}

static int applet_readlink(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    int canonical = 0;
    int no_newline = 0;
    int i;
    char out_buf[PATH_MAX];
    utility_matter_status_t st;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'f') {
                    canonical = 1;
                } else if (*p == 'n') {
                    no_newline = 1;
                } else {
                    fprintf(stderr, "readlink: unknown option '-%c'\n", *p);
                    return 1;
                }
            }
        } else {
            break;
        }
    }

    if (i >= argc) {
        fprintf(stderr, "readlink: missing operand\n");
        return 1;
    }

    if (canonical) {
        st = utility_truematter_readlink_f(ctx ? ctx->sysroot : NULL, argv[i], out_buf, sizeof(out_buf));
    } else {
        st = utility_truematter_readlink(argv[i], out_buf, sizeof(out_buf));
    }

    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "readlink: '%s': %s\n", argv[i], utility_matter_strerror(st));
        return 1;
    }

    if (no_newline) {
        fputs(out_buf, stdout);
    } else {
        printf("%s\n", out_buf);
    }
    return 0;
}

/* --- Archive & Stream Applets (Stage 2) --- */

static utility_matter_status_t ar_list_cb(
    const utility_ar_member_t *member,
    utility_stream_t          *member_stream,
    void                      *user_ctx
) {
    (void)member_stream;
    (void)user_ctx;
    printf("%s\n", member->name);
    return UTILITY_MATTER_OK;
}

static int applet_ar(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    const char *mode_arg;
    const char *ar_file;
    const char *out_dir;
    utility_matter_status_t st;

    if (argc < 3) {
        fprintf(stderr, "ar: usage: ar <t|x> <archive> [out_dir]\n");
        return 1;
    }
    mode_arg = argv[1];
    ar_file  = argv[2];
    out_dir  = (argc >= 4) ? argv[3] : ".";

    if (strchr(mode_arg, 't') != NULL) {
        int fd = open(ar_file, O_RDONLY);
        utility_stream_t in_s;
        utility_raw_fd_ctx_t in_ctx;
        if (fd < 0) {
            fprintf(stderr, "ar: cannot open '%s': %s\n", ar_file, utility_matter_strerror(utility_matter_errno_to_status(errno)));
            return 1;
        }
        utility_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, 1, 0);
        st = utility_darkmatter_iterate(&in_s, ar_list_cb, NULL);
        utility_rawmatter_close(&in_s);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "ar: '%s': %s\n", ar_file, utility_matter_strerror(st));
            return 1;
        }
        return 0;
    }

    if (strchr(mode_arg, 'x') != NULL) {
        st = utility_darkmatter_extract_file(ar_file, out_dir,
                                             ctx ? ctx->sysroot : NULL,
                                             ctx ? ctx->max_bytes : 0);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "ar: extract '%s': %s\n", ar_file, utility_matter_strerror(st));
            return 1;
        }
        return 0;
    }

    fprintf(stderr, "ar: unsupported mode '%s' (supported: t, x)\n", mode_arg);
    return 1;
}

static utility_matter_status_t tar_list_cb(
    const utility_entry_t *entry,
    utility_stream_t      *payload_stream,
    void                  *user_ctx
) {
    (void)payload_stream;
    (void)user_ctx;
    printf("%s\n", entry->path);
    return UTILITY_MATTER_OK;
}

static int applet_tar(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    int do_extract = 0;
    int do_list = 0;
    utility_format_t codec = UTILITY_FMT_UNKNOWN;
    const char *tar_file = NULL;
    const char *dest_dir = ".";
    int i;
    int fd;
    int close_fd = 1;
    utility_stream_t raw_s;
    utility_raw_fd_ctx_t raw_ctx;
    utility_stream_t dec_s;
    utility_flux_opts_t fopts;
    utility_tar_opts_t topts;
    utility_matter_status_t st;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            dest_dir = argv[++i];
        } else if (strcmp(argv[i], "--zstd") == 0) {
            codec = UTILITY_FMT_ZSTD;
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            tar_file = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'x') {
                    do_extract = 1;
                } else if (*p == 't') {
                    do_list = 1;
                } else if (*p == 'z') {
                    codec = UTILITY_FMT_GZIP;
                } else if (*p == 'J') {
                    codec = UTILITY_FMT_XZ;
                } else if (*p == 'v') {
                    (void)0;
                } else if (*p == 'f') {
                    if (p[1] != '\0') {
                        tar_file = p + 1;
                        break;
                    } else if (i + 1 < argc) {
                        tar_file = argv[++i];
                        break;
                    }
                }
            }
        }
    }

    if ((!do_extract && !do_list) || !tar_file) {
        fprintf(stderr, "tar: usage: tar <-xf|-tf> [-z|-J] <archive|-> [-C <dir>]\n");
        return 1;
    }

    if (strcmp(tar_file, "-") == 0) {
        fd = STDIN_FILENO;
        close_fd = 0;
        if (codec == UTILITY_FMT_UNKNOWN) {
            codec = UTILITY_FMT_RAW;
        }
    } else {
        fd = open(tar_file, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "tar: cannot open '%s': %s\n", tar_file, utility_matter_strerror(utility_matter_errno_to_status(errno)));
            return 1;
        }
        if (codec == UTILITY_FMT_UNKNOWN) {
            codec = utility_fluxmatter_format_from_name(tar_file);
        }
    }

    utility_rawmatter_init_fd_stream(&raw_s, &raw_ctx, fd, close_fd, 0);
    fopts.fmt           = codec;
    fopts.max_out_bytes = ctx ? ctx->max_bytes : 0;

    st = utility_fluxmatter_open_decompress(&raw_s, &fopts, &dec_s);
    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "tar: codec init failed: %s\n", utility_matter_strerror(st));
        utility_rawmatter_close(&raw_s);
        return 1;
    }

    memset(&topts, 0, sizeof(topts));
    topts.sysroot           = ctx ? ctx->sysroot : NULL;
    topts.max_total_bytes   = ctx ? ctx->max_bytes : 0;
    topts.strip_leading_dot = 1;

    if (do_list) {
        st = utility_submatter_iterate(&dec_s, &topts, tar_list_cb, NULL);
    } else {
        st = utility_submatter_extract_to_dir(&dec_s, dest_dir, &topts, 0);
    }

    utility_rawmatter_close(&dec_s);
    utility_rawmatter_close(&raw_s);

    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "tar: '%s': %s\n", tar_file, utility_matter_strerror(st));
        return 1;
    }
    return 0;
}

static int applet_codec_common(
    const utility_nullmatter_ctx_t *ctx,
    utility_format_t                fmt,
    const char                     *prog,
    int                             default_decomp,
    int                             argc,
    char                          **argv
) {
    const char *in_file = NULL;
    int do_decomp = default_decomp;
    int i;
    int fd;
    int close_fd = 1;
    utility_stream_t in_s;
    utility_stream_t out_s;
    utility_raw_fd_ctx_t in_ctx;
    utility_raw_fd_ctx_t out_ctx;
    utility_matter_status_t st;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            if (i < argc) {
                in_file = argv[i];
            }
            break;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'd') {
                    do_decomp = 1;
                }
            }
            continue;
        }
        in_file = argv[i];
        break;
    }

    if (!in_file || strcmp(in_file, "-") == 0) {
        fd = STDIN_FILENO;
        close_fd = 0;
    } else {
        fd = open(in_file, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "%s: cannot open '%s': %s\n", prog, in_file,
                    utility_matter_strerror(utility_matter_errno_to_status(errno)));
            return 1;
        }
    }

    utility_rawmatter_init_fd_stream(&in_s, &in_ctx, fd, close_fd, 0);
    utility_rawmatter_init_fd_stream(&out_s, &out_ctx, STDOUT_FILENO, 0, ctx ? ctx->max_bytes : 0);

    if (do_decomp) {
        st = utility_fluxmatter_decompress_stream(&in_s, &out_s, fmt, ctx ? ctx->max_bytes : 0);
    } else {
        st = utility_fluxmatter_compress_stream(&in_s, &out_s, fmt);
    }
    utility_rawmatter_close(&in_s);

    if (st != UTILITY_MATTER_OK) {
        fprintf(stderr, "%s: %s failed: %s\n", prog,
                do_decomp ? "decompress" : "compress",
                utility_matter_strerror(st));
        return 1;
    }
    return 0;
}

static int applet_gzip(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_GZIP, "gzip", 0, argc, argv);
}

static int applet_gunzip(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_GZIP, "gunzip", 1, argc, argv);
}

static int applet_xz(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_XZ, "xz", 0, argc, argv);
}

static int applet_unxz(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_XZ, "unxz", 1, argc, argv);
}

static int applet_zstd(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_ZSTD, "zstd", 0, argc, argv);
}

static int applet_unzstd(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_codec_common(ctx, UTILITY_FMT_ZSTD, "unzstd", 1, argc, argv);
}

/* --- Digest Applets (Stage 3: Clean-Room MD5 / SHA-256) --- */

static int applet_digest_common(const utility_nullmatter_ctx_t *ctx, int is_sha256, int argc, char **argv) {
    int check_mode = 0;
    int i;
    int rc = 0;
    const char *prog = is_sha256 ? "sha256sum" : "md5sum";

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) {
            check_mode = 1;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "%s: unknown option '%s'\n", prog, argv[i]);
            return 1;
        } else {
            break;
        }
    }

    if (check_mode) {
        if (i >= argc) {
            fprintf(stderr, "%s: -c requires a checksum file\n", prog);
            return 1;
        }
        for (; i < argc; i++) {
            int checked = 0;
            int failed = 0;
            utility_matter_status_t st = utility_digest_verify_manifest(
                argv[i], ctx ? ctx->sysroot : NULL, is_sha256, &checked, &failed);
            if (st != UTILITY_MATTER_OK) {
                fprintf(stderr, "%s: %d of %d checksums failed in '%s'\n", prog, failed, checked, argv[i]);
                rc = 1;
            }
        }
        return rc;
    }

    if (i >= argc) {
        char hex[65];
        utility_matter_status_t st = is_sha256
            ? utility_digest_file_sha256("-", hex)
            : utility_digest_file_md5("-", hex);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "%s: stdin: %s\n", prog, utility_matter_strerror(st));
            return 1;
        }
        printf("%s  -\n", hex);
        return 0;
    }

    for (; i < argc; i++) {
        char hex[65];
        utility_matter_status_t st = is_sha256
            ? utility_digest_file_sha256(argv[i], hex)
            : utility_digest_file_md5(argv[i], hex);
        if (st != UTILITY_MATTER_OK) {
            fprintf(stderr, "%s: '%s': %s\n", prog, argv[i], utility_matter_strerror(st));
            rc = 1;
        } else {
            printf("%s  %s\n", hex, argv[i]);
        }
    }
    return rc;
}

static int applet_md5sum(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_digest_common(ctx, 0, argc, argv);
}

static int applet_sha256sum(const utility_nullmatter_ctx_t *ctx, int argc, char **argv) {
    return applet_digest_common(ctx, 1, argc, argv);
}

static const utility_applet_desc_t g_applets[] = {
    { "mkdir",     "Create directories recursively (utility_neomatter)",
      { "-p", "-m", NULL }, 2, applet_mkdir },
    { "rm",        "Non-symlink-following safe removal (utility_voidmatter)",
      { "-r", "-f", "-rf", NULL }, 3, applet_rm },
    { "cp",        "Chunked atomic file/tree copy (utility_neomatter)",
      { "-a", "-r", "-p", "-f", NULL }, 4, applet_cp },
    { "ln",        "Jail-checked symlink/hardlink (utility_mirrormatter)",
      { "-s", "-f", "-sf", "-n", NULL }, 4, applet_ln },
    { "chmod",     "POSIX octal mode restoration (utility_spinmatter)",
      { NULL }, 0, applet_chmod },
    { "chown",     "Numeric uid:gid lchown restoration (utility_spinmatter)",
      { "-h", "-H", NULL }, 2, applet_chown },
    { "touch",     "Nanosecond utimensat timestamps (utility_spinmatter)",
      { "-c", "-t", "-r", NULL }, 3, applet_touch },
    { "readlink",  "Loop-safe symlink resolution (utility_truematter)",
      { "-f", "-n", NULL }, 2, applet_readlink },
    { "ar",        "Clean-room ar archive parser (utility_darkmatter)",
      { "t", "x", "-t", "-x", NULL }, 4, applet_ar },
    { "tar",       "USTAR/GNU/PAX streaming tar (utility_submatter/oddmatter)",
      { "-xf", "-tf", "-xzf", "-xJf", "-C", NULL }, 5, applet_tar },
    { "gzip",      "Clean-room gzip compress/decompress (utility_deflate)",
      { "-d", "-c", "-dc", NULL }, 3, applet_gzip },
    { "gunzip",    "Clean-room gzip decompression (utility_deflate)",
      { "-c", "-d", NULL }, 2, applet_gunzip },
    { "zcat",      "Clean-room gzip stream to stdout (utility_deflate)",
      { NULL }, 0, applet_gunzip },
    { "xz",        "Clean-room xz/LZMA2 compress/decompress (utility_xz)",
      { "-d", "-c", "-dc", NULL }, 3, applet_xz },
    { "unxz",      "Clean-room xz/LZMA2 decompression (utility_xz)",
      { "-c", "-d", NULL }, 2, applet_unxz },
    { "xzcat",     "Clean-room xz/LZMA2 stream to stdout (utility_xz)",
      { NULL }, 0, applet_unxz },
    { "zstd",      "Clean-room RFC 8878 zstd compress/decompress (utility_zstd)",
      { "-d", "-c", "-dc", NULL }, 3, applet_zstd },
    { "unzstd",    "Clean-room RFC 8878 zstd decompression (utility_zstd)",
      { "-c", "-d", NULL }, 2, applet_unzstd },
    { "zstdcat",   "Clean-room RFC 8878 zstd stream to stdout (utility_zstd)",
      { NULL }, 0, applet_unzstd },
    { "md5sum",    "Clean-room RFC 1321 MD5 digests (utility_digestion)",
      { "-c", NULL }, 1, applet_md5sum },
    { "sha256sum", "Clean-room FIPS 180-4 SHA-256 digests (utility_digestion)",
      { "-c", NULL }, 1, applet_sha256sum }
};

int utility_nullmatter_is_applet(const char *utility_name) {
    size_t i;
    size_t count = sizeof(g_applets) / sizeof(g_applets[0]);

    if (!utility_name || utility_name[0] == '\0') {
        return 0;
    }
    for (i = 0; i < count; i++) {
        if (strcmp(g_applets[i].name, utility_name) == 0) {
            return 1;
        }
    }
    return 0;
}

int utility_nullmatter_get_applets(const utility_applet_desc_t **out_applets) {
    if (out_applets) {
        *out_applets = g_applets;
    }
    return (int)(sizeof(g_applets) / sizeof(g_applets[0]));
}

int utility_nullmatter_get_applet_flags(
    const char   *utility_name,
    const char ***out_flags
) {
    size_t i;
    size_t count = sizeof(g_applets) / sizeof(g_applets[0]);

    if (!utility_name || utility_name[0] == '\0') {
        if (out_flags) *out_flags = NULL;
        return -1;
    }
    for (i = 0; i < count; i++) {
        if (strcmp(g_applets[i].name, utility_name) == 0) {
            if (out_flags) {
                *out_flags = (const char **)g_applets[i].flags;
            }
            return g_applets[i].flag_count;
        }
    }
    if (out_flags) *out_flags = NULL;
    return -1;
}

int utility_nullmatter_dispatch(
    const utility_nullmatter_ctx_t *ctx,
    const char                     *utility_name,
    int                             argc,
    char                          **argv
) {
    size_t i;
    size_t count = sizeof(g_applets) / sizeof(g_applets[0]);

    if (!utility_name || utility_name[0] == '\0') {
        return 1;
    }
    for (i = 0; i < count; i++) {
        if (strcmp(g_applets[i].name, utility_name) == 0) {
            return g_applets[i].fn(ctx, argc, argv);
        }
    }
    fprintf(stderr, "utility-nullmatter: unknown utility '%s'\n", utility_name);
    return 127;
}

void utility_nullmatter_print_applets(void) {
    size_t i;
    size_t count = sizeof(g_applets) / sizeof(g_applets[0]);

    for (i = 0; i < count; i++) {
        printf("  %-10s %s\n", g_applets[i].name, g_applets[i].summary);
    }
}
