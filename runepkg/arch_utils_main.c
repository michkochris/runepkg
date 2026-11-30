/******************************************************************************
- Filename:    arch_utils_main.c
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Standalone multi-call arch-utils CLI entrypoint sharing the exact clean-room C89 matter core with runepkg
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <stdio.h>
#include <string.h>

#include "runepkg_nullmatter.h"
#include "runepkg_config.h"
#include "runepkg_completion.h"

static const char *base_name(const char *path) {
    const char *slash;
    if (!path) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

int main(int argc, char **argv) {
    runepkg_nullmatter_ctx_t ctx;
    const char *prog;
    int arg_idx = 1;

    memset(&ctx, 0, sizeof(ctx));

    if (argc >= 4 && getenv("COMP_LINE") != NULL) {
        g_completion_mode = true;
        handle_binary_completion(argv[argc - 2], argv[argc - 1]);
        return 0;
    }

    /* Support busybox-style symlink multi-call invocation (e.g. argv[0] == "mkdir") */
    prog = base_name((argc > 0 && argv[0]) ? argv[0] : "arch-utils");
    if (strcmp(prog, "arch-utils") != 0 && runepkg_nullmatter_is_applet(prog)) {
        return runepkg_nullmatter_dispatch(&ctx, prog, argc, argv);
    }

    /* Optional global --sysroot=<path> flag before utility name */
    while (arg_idx < argc && strncmp(argv[arg_idx], "--sysroot=", 10) == 0) {
        ctx.sysroot = argv[arg_idx] + 10;
        arg_idx++;
    }

    if (arg_idx >= argc ||
        strcmp(argv[arg_idx], "-h") == 0 ||
        strcmp(argv[arg_idx], "--help") == 0 ||
        strcmp(argv[arg_idx], "--list") == 0) {
        printf("arch-utils: GPLv3 Clean-room implementations of utilities:\n");
        printf("  ar tx | tar -xtzJvfC | gzip -dc | xz -dc | zstd -dc | mkdir -pm | rm -rRf | cp -arRpf | ln -sfn | chmod | chown -hH | touch -ctr | md5sum -c | sha256sum -c | readlink -fn\n\n");
        printf("Usage: arch-utils [--sysroot=<dir>] <utility> [ARGS...]\n\n");
        printf("Registered utilities & applets:\n");
        runepkg_nullmatter_print_applets();
        return 0;
    }

    return runepkg_nullmatter_dispatch(&ctx, argv[arg_idx], argc - arg_idx, argv + arg_idx);
}
