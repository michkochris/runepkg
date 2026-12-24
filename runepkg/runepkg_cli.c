/******************************************************************************
- Filename:    utility_cli.c
- Author:      <michkochris@gmail.com>
- Date:        2026-08-26
- Description: Core command-line interface entry point for runepkg package manager
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <errno.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <glob.h>

#include "utility_portable.h"
#include "runepkg_config.h"
#include "runepkg_state.h"
#include "utility_package.h"
#include "utility_hashtable.h"
#include "runepkg_storage.h"
#include "runepkg_util.h"
#include "runepkg_handle.h"
#include "runepkg_completion.h"
#include "utility_host.h"
#include "runepkg_host.h"
#include "utility_psychic.h"
#include "utility_antimatter.h"
#include "utility_nullmatter.h"
#include "utility_tri_pkg.h"

#if defined(RUNEPKG_EXTENDED_FFI) || defined(ENABLE_CPP_FFI)
#include "runepkg_ffi.h"
#endif

#define MAX_COLLECTED_PKGS 1024

typedef struct {
    const char *raw_target;
    int target_error;
    int show_help;
    int show_version;
    int applet_index;
} CliPlan;

/* Global variables are defined in utility_config.c */

extern void handle_print_autopool(void);

static int is_target_flag(const char *arg) {
    if (!arg) {
        return 0;
    }
    return (strcmp(arg, "--target") == 0 || strncmp(arg, "--target=", 9) == 0);
}

static int consume_target_arg(int argc, char *argv[], int *idx) {
    int i = *idx;
    if (i + 1 >= argc || !argv[i + 1]) {
        return 0;
    }
    if (strncmp(argv[i + 1], "--target=", 9) == 0) {
        *idx = i + 1;
        return 1;
    }
    if (strcmp(argv[i + 1], "--target") == 0) {
        *idx = i + 1;
        if (*idx + 1 < argc && argv[*idx + 1][0] != '-') {
            *idx = *idx + 1;
        }
        return 1;
    }
    return 0;
}

static void parse_cli_plan(int argc, char *argv[], CliPlan *plan) {
    int i;

    memset(plan, 0, sizeof(*plan));

    for (i = 1; i < argc; ++i) {
        /*
         * Stop global flag scanning at the first built-in utility applet token
         * so applet flags (e.g. chown -h, rm -rf, cp -a, ar -x) are never
         * intercepted by runepkg's own option parser.
         */
        if (utility_nullmatter_is_applet(argv[i])) {
            plan->applet_index = i;
            break;
        }

        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            g_verbose_mode = 1;
        } else if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--force") == 0) {
            g_force_mode = 1;
        } else if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--debug") == 0) {
            g_debug_mode = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            plan->show_help = 1;
        } else if (strcmp(argv[i], "--version") == 0) {
            plan->show_version = 1;
        } else if (strncmp(argv[i], "--target=", 9) == 0) {
            const char *val = argv[i] + 9;
            if (val[0] == '\0') {
                plan->target_error = 1;
            } else {
                plan->raw_target = val;
            }
        } else if (strcmp(argv[i], "--target") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                plan->raw_target = argv[++i];
            } else {
                plan->target_error = 1;
            }
        }
    }
}

static int apply_target_plan(const CliPlan *plan) {
    utility_target_spec_t spec;
    char canonical_profile[256];
    const char *prophecy_arch;

    if (plan->target_error) {
        fprintf(stderr, "\033[1;31mError:\033[0m --target requires a non-empty profile (e.g. arm64:aarch64-linux-gnu).\n");
        return -1;
    }

    if (!plan->raw_target) {
        return 0;
    }

    memset(&spec, 0, sizeof(spec));
    if (utility_psychic_parse_target_arch(plan->raw_target, &spec) == 0 && spec.gnu_triplet) {
        snprintf(canonical_profile, sizeof(canonical_profile), "%s", spec.gnu_triplet);
        utility_psychic_free_target_spec(&spec);
    } else {
        snprintf(canonical_profile, sizeof(canonical_profile), "%s", plan->raw_target);
    }

    utility_config_activate_profile(canonical_profile);

    if (g_target_sysroot && g_target_sysroot[0] != '\0') {
        prophecy_arch = g_active_profile ? g_active_profile->deb_host_arch : g_target_arch;
        if (g_system_install_root) {
            free(g_system_install_root);
        }
        g_system_install_root = strdup(g_target_sysroot);
        utility_log_verbose("[psychic] Target Sysroot Activated: %s (Arch: %s)\n",
            g_system_install_root, prophecy_arch ? prophecy_arch : "amd64");
        utility_psychic_prophecy_check(g_system_install_root, prophecy_arch);
    }

    return 0;
}

static int collect_pkg_args(int argc, char *argv[], int *idx, const char *out_pkgs[], int max_pkgs) {
    int count = 0;

    while (*idx + 1 < argc) {
        const char *next_arg;
        if (consume_target_arg(argc, argv, idx)) {
            continue;
        }
        next_arg = argv[*idx + 1];
        if (strcmp(next_arg, "-f") == 0 || strcmp(next_arg, "--force") == 0) {
            g_force_mode = 1;
            (*idx)++;
            continue;
        }
        if (strcmp(next_arg, "-v") == 0 || strcmp(next_arg, "--verbose") == 0) {
            g_verbose_mode = 1;
            (*idx)++;
            continue;
        }
        if (strcmp(next_arg, "-d") == 0 || strcmp(next_arg, "--debug") == 0) {
            g_debug_mode = 1;
            (*idx)++;
            continue;
        }
        if (next_arg[0] == '-') {
            break;
        }
        if (count < max_pkgs) {
            out_pkgs[count++] = next_arg;
        }
        (*idx)++;
    }

    return count;
}

void usage(void) {
    printf("runepkg (absolute tooling/rescue package manager)\n\n");
    printf("runepkg arch-utils: GPLv3 Clean-room implementations of utilities:\n");
    printf("  ar tx | tar -xtzJvfC | gzip -dc | xz -dc | zstd -dc | mkdir -pm | rm -rRf | cp -arRpf | ln -sfn | chmod | chown -hH | touch -ctr | md5sum -c | sha256sum -c | readlink -fn\n\n");
    printf("Usage:\n");
    printf("  runepkg <COMMAND> [OPTIONS] [ARGUMENTS]\n\n");

    printf("Core Package Management (Local/Low-Level):\n");
    printf("  sync                                    Synchronize host package database with system state.\n");
    printf("  -i, --install <deb|pkg>...              Install .deb files or repository packages.\n");
    printf("      --install -                         Read .deb paths from stdin.\n");
    printf("      --install @file                     Read .deb paths from a list file.\n");
    printf("  -u, --unpack <package.deb> [dest_dir]   Unpack a .deb into a local staging directory (control/ & data/);\n");
    printf("                                          does not modify system state or package database.\n");
    printf("  -r, --remove <package-name>             Remove an installed package.\n");
    printf("      --remove -                          Read package names from stdin.\n");
    printf("      --remove @file                      Read package names from a list file.\n");
    printf("  -l, --list [pattern]                    List installed packages (optionally matching pattern).\n");
    printf("  -s, --status <package-name>             Show detailed info about an installed package.\n");
    printf("  -L, --list-files <package-name>         List all files owned by an installed package.\n");
    printf("  -S, --search <file-path>                Search installed packages for a specific file.\n");
    printf("  -m, --md5check <package-name>           Verify MD5 checksums of an installed package.\n");
    printf("  -b, --build [staging_dir] [output.deb]  Build a .deb package from a local staging directory structure.\n");
    printf("  -v, --verbose                           Enable verbose output (detailed logging).\n");
    printf("  -d, --debug                             Enable debug output (developer traces).\n");
    printf("  -f, --force                             Force install/upgrade despite missing dependencies.\n");
    printf("      --version                           Print version and license information.\n");
    printf("  -h, --help                              Display this help message.\n\n");

    printf("Advanced Repository Management (Network/FFI):\n");
    printf("  update                                  Sync metadata and check for upgradable packages.\n");
    printf("  upgrade                                 Download and install all available upgrades.\n");
    printf("  search <pkg|pattern>                    Search repositories for packages or patterns.\n");
    printf("                                          (Use \"quotes\" to search for multiple words).\n");
    printf("  info <pkg>...                           Show repository information for a package.\n");
    printf("  depends, resolve-tree <pkg>             Recursive ASCII tree visualization of target depends.\n");
    printf("  build-depends, resolve-build-tree <pkg> Recursive ASCII tree visualization of target build depends.\n");
    printf("  cross-depends, resolve-cross-tree <pkg> Cross-build tree (host toolchain + target build depends).\n\n");

    printf("Download Utilities:\n");
    printf("  download-only <pkg>...                  Download a .deb to download_dir without dependencies.\n");
    printf("  download-depends <pkg>...               Download a .deb and its binary dependencies.\n");
    printf("  download-build-depends <pkg>...         Download binary .debs required to build a source package.\n\n");

    printf("Maintenance & Diagnostics:\n");
    printf("      --target[=<profile>]                Switch sysroot to target profile (e.g. arm64:aarch64-linux-gnu)\n");
    printf("                                          and execute psychic pre-flight prophecy checks.\n");
    printf("      --remove-profile <profile>          Safely teardown and purge target sysroot and self-contained DB.\n");
    printf("      --print-config                      Print all active path and repository settings.\n");
    printf("      --print-config-file                 Show the path to the runepkgconfig file in use.\n");
    printf("      --print-pkglist-file                Show paths to the autocomplete index files.\n");
    printf("      --print-autopool                    Print the contents of the consolidated autocomplete pool.\n");
    printf("      --rebuild-autocomplete              Rebuild the local package name index.\n");
    printf("  transactions [list|inspect <ts|log>]   Audit FSM execution logs, inspect journals, or recover crashed runs.\n");
    printf("                                          Accepts a timestamp or absolute path to a .log file.\n");
    printf("                                          Guarantees atomic state and system integrity by tracking\n");
    printf("                                          transactional boundaries from start to finish.\n");
    printf("  verify <pkg>                            Cryptographic package verification using GPG.\n\n");
    printf("runepkg arch-utils: GPLv3 Clean-room implementations of utilities:\n");
    printf("  ar tx | tar -xtzJvfC | gzip -dc | xz -dc | zstd -dc | mkdir -pm | rm -rRf | cp -arRpf | ln -sfn | chmod | chown -hH | touch -ctr | md5sum -c | sha256sum -c | readlink -fn\n\n");

    handle_version();
}

static int handle_remove_profile(const char *profile_arg) {
    utility_target_spec_t spec;
    char canonical_profile[256];
    char sysroot_path[PATH_MAX];
    char db_dir[PATH_MAX];
    char real_sysroot[PATH_MAX];

    if (!profile_arg || profile_arg[0] == '\0') {
        fprintf(stderr, "\033[1;31mError:\033[0m Target profile name required for removal.\n");
        return -1;
    }

    memset(&spec, 0, sizeof(spec));
    if (utility_psychic_parse_target_arch(profile_arg, &spec) == 0 && spec.gnu_triplet) {
        snprintf(canonical_profile, sizeof(canonical_profile), "%s", spec.gnu_triplet);
        utility_psychic_free_target_spec(&spec);
    } else {
        snprintf(canonical_profile, sizeof(canonical_profile), "%s", profile_arg);
    }

    utility_config_get_profile_paths(canonical_profile, sysroot_path, sizeof(sysroot_path), db_dir, sizeof(db_dir));

    if (!utility_util_file_exists(sysroot_path)) {
        printf("\033[1;34m[profile]\033[0m Profile '%s' at %s is already absent (clean no-op).\n", canonical_profile, sysroot_path);
        return 0;
    }

    if (!realpath(sysroot_path, real_sysroot)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Failed to resolve realpath for %s: %s\n", sysroot_path, strerror(errno));
        return -1;
    }

    /* Boundary Check: realpath MUST start with /mnt/runepkg/ and NOT be /, /mnt, or /mnt/runepkg */
    if (strcmp(real_sysroot, "/") == 0 || strcmp(real_sysroot, "/mnt") == 0 ||
        strcmp(real_sysroot, "/mnt/runepkg") == 0 || strcmp(real_sysroot, "/mnt/runepkg/") == 0 ||
        strncmp(real_sysroot, "/mnt/runepkg/", 13) != 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m Refusing to remove dangerous path: %s\n", real_sysroot);
        return -1;
    }

    printf("\033[1;33m[purge-profile]\033[0m Removing target sysroot and self-contained DB: %s\n", real_sysroot);
    if (utility_storage_remove_directory_tree(real_sysroot) == 0) {
        printf("\033[1;32m[purge-profile]\033[0m Profile '%s' cleanly removed.\n", canonical_profile);
        return 0;
    } else {
        fprintf(stderr, "\033[1;31mError:\033[0m Failed to remove directory: %s\n", real_sysroot);
        return -1;
    }
}

static const char *cli_basename(const char *path) {
    const char *slash;
    if (!path) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

int utility_main(int argc, char *argv[]) {
    CliPlan plan;
    const char *prog_name;
    int i;
    int cli_failed = 0;
    int init_rc;

    /* Multi-call symlink invocation (e.g. symlink /opt/arch-utils/bin/tar -> runepkg) */
    prog_name = cli_basename((argc > 0 && argv[0]) ? argv[0] : "runepkg");
    if (strcmp(prog_name, "runepkg") != 0 && utility_nullmatter_is_applet(prog_name)) {
        utility_nullmatter_ctx_t nctx;
        memset(&nctx, 0, sizeof(nctx));
        return utility_nullmatter_dispatch(&nctx, prog_name, argc, argv);
    }

    /* Fast-path Layer 0 unified shell completion script & live --complete-line */
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--completion-script") == 0 || strcmp(argv[i], "completion-script") == 0) {
            utility_tri_pkg_print_completion_script(
                (prog_name && prog_name[0] != '\0') ? prog_name : "runepkg",
                stdout
            );
            return EXIT_SUCCESS;
        }
        if (strcmp(argv[i], "--complete-line") == 0 || strcmp(argv[i], "complete-line") == 0) {
            utility_tri_cfg_t tcfg;
            const char *cline = (i + 1 < argc) ? argv[i + 1] : getenv("COMP_LINE");
            const char *cpoint_s = getenv("COMP_POINT");
            size_t cpoint = cline ? strlen(cline) : 0U;
            utility_error_t crc;
            if (cpoint_s && cpoint_s[0] != '\0') {
                cpoint = (size_t)strtoul(cpoint_s, NULL, 10);
            }
            if (utility_tri_cfg_load_default(&tcfg) != UTILITY_SUCCESS) {
                utility_tri_cfg_init(&tcfg);
            }
            crc = utility_tri_pkg_complete_line(
                &tcfg,
                UTILITY_DISTRO_DEBIAN,
                UTILITY_COMPLETE_MODE_RUNEPKG,
                cline,
                cpoint,
                99U,
                stdout
            );
            return (crc == UTILITY_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }

    if (argc >= 4 && getenv("COMP_LINE") != NULL && is_completion_trigger(argv)) {
        g_completion_mode = 1;
        handle_binary_completion(argv[argc - 2], argv[argc - 1]);
        return 0;
    }

    parse_cli_plan(argc, argv, &plan);

    /*
     * Fast-path zero-dependency applet execution:
     * Runs without requiring utility_init() or host config/DB so rescue commands
     * survive unconditionally under PATH=/nonexistent on wiped/minimal hosts.
     */
    if (plan.applet_index > 0) {
        utility_nullmatter_ctx_t nctx;

        if (plan.raw_target) {
            if (apply_target_plan(&plan) != 0) {
                return EXIT_FAILURE;
            }
        }

        memset(&nctx, 0, sizeof(nctx));
        nctx.sysroot = (g_target_sysroot && g_target_sysroot[0] != '\0') ? g_target_sysroot : NULL;
        nctx.verbose = g_verbose_mode ? 1 : 0;

        return utility_nullmatter_dispatch(
            &nctx,
            argv[plan.applet_index],
            argc - plan.applet_index,
            argv + plan.applet_index
        );
    }

    /* If --target was not passed on CLI, execute decontamination plunger check */
    if (!plan.raw_target) {
        utility_antimatter_plunger(g_verbose_mode);
    }

    utility_log_verbose("=== RUNEPKG STARTUP ANALYSIS ===\n");
    utility_log_verbose("Command line arguments: %d\n", argc);
    if (g_verbose_mode) {
        for (i = 0; i < argc; i++) {
            printf("[DEBUG-VV] argv[%d] = '%s'\n", i, argv[i]);
        }
    }
    utility_log_verbose("Verbose mode: %s\n", g_verbose_mode ? "ENABLED" : "disabled");

    if (plan.show_help) {
        usage();
        return EXIT_SUCCESS;
    }
    if (plan.show_version) {
        handle_version();
        return EXIT_SUCCESS;
    }
    if (argc < 2) {
        usage();
        return EXIT_FAILURE;
    }

    /* Target Activation Pass: MUST execute before utility_init() so DB pathing is set */
    if (apply_target_plan(&plan) != 0) {
        return EXIT_FAILURE;
    }

    utility_log_verbose("Starting runepkg with %d arguments\n", argc);
    init_rc = utility_init();
    if (init_rc != 0) {
        utility_log_verbose("Critical error during program initialization. Exiting.\n");
        utility_cleanup();
        return EXIT_FAILURE;
    }

    /* Cold-Start Environment Probe (Polish Item 2): Probes active target sysroot after flags and init */
    utility_antimatter_probe_environment(g_system_install_root, &g_env_info);

    for (i = 1; i < argc; ++i) {
        if (is_target_flag(argv[i])) {
            if (strcmp(argv[i], "--target") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
                i++;
            }
            continue;
        }

        utility_log_verbose("[DEBUG-CLI-LOOP] i=%d argv[%d]='%s'\n", i, i, argv[i]);

        if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--install") == 0 || strcmp(argv[i], "install") == 0) {
#ifdef ENABLE_CPP_FFI
            const char *repo_pkgs[MAX_COLLECTED_PKGS];
            int repo_pkg_count = 0;
#endif

            if (i + 1 < argc) {
                while (i + 1 < argc) {
                    char *next_arg;
                    if (consume_target_arg(argc, argv, &i)) {
                        continue;
                    }
                    next_arg = argv[i + 1];
                    if (strcmp(next_arg, "-") == 0) {
                        i++;
                        handle_install_stdin();
                        g_did_install = 1;
                        break;
                    }
                    if (next_arg[0] == '@') {
                        i++;
                        handle_install_listfile(next_arg + 1);
                        g_did_install = 1;
                        continue;
                    }
                    if (strcmp(next_arg, "-f") == 0 || strcmp(next_arg, "--force") == 0) {
                        g_force_mode = 1;
                        i++;
                        continue;
                    }
                    if (strcmp(next_arg, "-v") == 0 || strcmp(next_arg, "--verbose") == 0) {
                        g_verbose_mode = 1;
                        i++;
                        continue;
                    }
                    if (strcmp(next_arg, "-d") == 0 || strcmp(next_arg, "--debug") == 0) {
                        g_debug_mode = 1;
                        i++;
                        continue;
                    }
                    if (next_arg[0] == '-') {
                        break;
                    }

                    if (utility_util_file_exists(next_arg)) {
                        if (handle_install(next_arg) == 0) {
                            g_did_install = 1;
                        } else {
                            cli_failed = 1;
                        }
                    } else {
                        PkgInfo *info = NULL;
                        int is_eligible_upgrade = 0;
                        char *repo_ver = NULL;
                        char conflict_err[512];
                        int has_conflict = 0;

                        if (utility_main_hash_table) {
                            info = utility_hash_search(utility_main_hash_table, next_arg);
                        }

#if defined(RUNEPKG_EXTENDED_FFI) || defined(ENABLE_CPP_FFI)
                        repo_ver = utility_repo_get_candidate_version(next_arg);
                        if (info && info->version && repo_ver) {
                            if (utility_util_compare_versions(repo_ver, info->version) > 0) {
                                is_eligible_upgrade = 1;
                            }
                        }
#endif

                        /* Pre-flight conflict check BEFORE "already installed" check */
                        memset(conflict_err, 0, sizeof(conflict_err));
                        if (utility_storage_check_conflict(next_arg, repo_ver ? repo_ver : "", conflict_err, sizeof(conflict_err)) == 1) {
                            has_conflict = 1;
                        }

                        if (has_conflict && !g_force_mode) {
                            fprintf(stderr, "\033[1;31m[conflict]\033[0m %s. Use -f/--force to override.\n", conflict_err[0] ? conflict_err : "Unresolvable package conflict");
                            cli_failed = 1;
                        } else if (info && !is_eligible_upgrade && !g_force_mode) {
                            printf("Package %s is already installed (%s). Use -f/--force to reinstall.\n", next_arg, info->version ? info->version : "unknown");
                        } else {
                            if (has_conflict && g_force_mode) {
                                printf("\033[1;33m[override]\033[0m Overriding conflict: %s\n", conflict_err);
                            }
#if defined(RUNEPKG_EXTENDED_FFI) || defined(ENABLE_CPP_FFI)
                            if (utility_repo_package_exists(next_arg)) {
                                if (repo_pkg_count < MAX_COLLECTED_PKGS) {
                                    repo_pkgs[repo_pkg_count++] = next_arg;
                                }
                            } else {
                                if (strchr(next_arg, '.') || strchr(next_arg, '/')) {
                                    fprintf(stderr, "\033[1;31mError:\033[0m File '%s' not found.\n", next_arg);
                                    cli_failed = 1;
                                } else {
                                    if (repo_pkg_count < MAX_COLLECTED_PKGS) {
                                        repo_pkgs[repo_pkg_count++] = next_arg;
                                    }
                                }
                            }
#else
                            if (strchr(next_arg, '.') || strchr(next_arg, '/')) {
                                fprintf(stderr, "\033[1;31mError:\033[0m File '%s' not found.\n", next_arg);
                                cli_failed = 1;
                            } else if (handle_install_repo_or_file(next_arg) == 0) {
                                g_did_install = 1;
                            } else {
                                cli_failed = 1;
                            }
#endif
                        }
                        if (repo_ver) {
                            free(repo_ver);
                        }
                    }
                    i++;
                }

#if defined(RUNEPKG_EXTENDED_FFI) || defined(ENABLE_CPP_FFI)
                if (repo_pkg_count > 0) {
                    if (utility_repo_install_multiple(repo_pkgs, repo_pkg_count) == 0) {
                        g_did_install = 1;
                        if (g_system_install_root) {
                            const char *prophecy_arch = g_active_profile ? g_active_profile->deb_host_arch : g_target_arch;
                            utility_psychic_prophecy_check(g_system_install_root, prophecy_arch);
                        }
                    } else {
                        cli_failed = 1;
                    }
                }
#endif
            } else {
                handle_install_stdin();
            }
        } else if (strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "--unpack") == 0 || strcmp(argv[i], "unpack") == 0) {
            if (i + 1 < argc) {
                const char *deb_file = argv[i + 1];
                const char *dest_dir = NULL;
                if (i + 2 < argc && argv[i + 2][0] != '-') {
                    dest_dir = argv[i + 2];
                    i += 2;
                } else {
                    i += 1;
                }
                if (handle_unpack(deb_file, dest_dir) != 0) {
                    cli_failed = 1;
                }
            } else {
                printf("Error: --unpack requires a .deb file path.\n");
                cli_failed = 1;
            }
        } else if (strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "--md5check") == 0) {
            if (i + 1 < argc) {
                handle_md5_check(argv[i + 1]);
                i++;
            } else {
                printf("Error: --md5check requires a package name.\n");
                cli_failed = 1;
            }
        } else if (strcmp(argv[i], "--remove-profile") == 0 || strcmp(argv[i], "--purge-profile") == 0 || strcmp(argv[i], "remove-profile") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                if (handle_remove_profile(argv[i + 1]) != 0) {
                    cli_failed = 1;
                }
                i++;
            } else {
                fprintf(stderr, "\033[1;31mError:\033[0m remove-profile requires a target profile name (e.g. arm64:aarch64-linux-gnu).\n");
                cli_failed = 1;
            }
        } else if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--remove") == 0 || strcmp(argv[i], "remove") == 0) {
            if (i + 1 < argc && (strcmp(argv[i + 1], "--remove-profile") == 0 || strcmp(argv[i + 1], "profile") == 0)) {
                if (i + 2 < argc && argv[i + 2][0] != '-') {
                    if (handle_remove_profile(argv[i + 2]) != 0) {
                        cli_failed = 1;
                    }
                    i += 2;
                } else {
                    fprintf(stderr, "\033[1;31mError:\033[0m -r --remove-profile requires a target profile name.\n");
                    cli_failed = 1;
                }
            } else {
                char *removed_packages[100];
                int removed_count = 0;
                char *failed_packages[100];
                int failed_count = 0;
                int j;

                if (i + 1 < argc) {
                    while (i + 1 < argc) {
                        char *next_arg;
                        if (consume_target_arg(argc, argv, &i)) {
                            continue;
                        }
                        next_arg = argv[i + 1];
                        if (strcmp(next_arg, "-") == 0) {
                            i++;
                            handle_remove_stdin();
                            break;
                        }
                        if (next_arg[0] == '@') {
                            i++;
                            handle_remove_listfile(next_arg + 1);
                            break;
                        }
                        if (next_arg[0] == '-') {
                            break;
                        }
                        {
                            int ret = handle_remove(next_arg);
                            if (ret == 0) {
                                if (removed_count < 100) {
                                    removed_packages[removed_count++] = strdup(next_arg);
                                }
                            } else if (ret == -2) {
                            } else if (ret != 0) {
                                cli_failed = 1;
                                if (failed_count < 100) {
                                    failed_packages[failed_count++] = strdup(next_arg);
                                }
                            }
                        }
                        i++;
                    }
                } else {
                    if (isatty(STDIN_FILENO)) {
                        fprintf(stderr, "\033[1;31mError:\033[0m remove command requires a package name or '-' for stdin.\n");
                        cli_failed = 1;
                    } else {
                        handle_remove_stdin();
                    }
                }

                if (removed_count > 0) {
                    printf("Successfully removed packages:\n");
                    for (j = 0; j < removed_count; j++) {
                        if (j > 0) {
                            printf(" ");
                        }
                        printf("%s", removed_packages[j]);
                        free(removed_packages[j]);
                    }
                    printf("\n");
                }

                if (failed_count > 0) {
                    printf("Failed to find packages:\n");
                    for (j = 0; j < failed_count; j++) {
                        char suggestions[10][PATH_MAX];
                        int suggestion_count;

                        printf("'%s' not installed... did you mean?\n\n", failed_packages[j]);

                        suggestion_count = utility_util_get_package_suggestions(failed_packages[j], g_utility_db_dir, suggestions, 10);
                        if (suggestion_count > 0) {
                            const char *items[10];
                            int k;
                            for (k = 0; k < suggestion_count; k++) {
                                items[k] = suggestions[k];
                            }
                            utility_util_print_columns(items, suggestion_count, "    ");
                        }

                        free(failed_packages[j]);
                    }
                }
            }
        } else if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--list") == 0 || strcmp(argv[i], "list") == 0) {
            const char *pattern = NULL;
            while (i + 1 < argc) {
                if (consume_target_arg(argc, argv, &i)) {
                    continue;
                }
                if (argv[i + 1][0] != '-') {
                    pattern = argv[i + 1];
                    i++;
                }
                break;
            }
            handle_list(pattern);
        } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--status") == 0 || strcmp(argv[i], "status") == 0) {
            if (i + 1 < argc) {
                char *next_arg = argv[i + 1];
                if (next_arg[0] == '-' && (strcmp(next_arg, "-L") == 0 || strcmp(next_arg, "--list-files") == 0)) {
                    if (i + 2 < argc && argv[i + 2][0] != '-') {
                        int ret = handle_status(argv[i + 2]);
                        if (ret != -2 && ret != 0) {
                            cli_failed = 1;
                            utility_log_verbose("Error: Failed to get status for package '%s'.", argv[i + 2]);
                        }
                        handle_list_files(argv[i + 2]);
                        i += 2;
                    } else {
                        cli_failed = 1;
                        utility_log_verbose("Error: -s/--status with -L requires a package name.");
                    }
                } else if (next_arg[0] == '-' && (strcmp(next_arg, "-r") == 0 || strcmp(next_arg, "--remove") == 0)) {
                    if (i + 2 < argc && argv[i + 2][0] != '-') {
                        int ret = handle_status(argv[i + 2]);
                        int rem_ret;
                        if (ret != -2 && ret != 0) {
                            cli_failed = 1;
                            utility_log_verbose("Error: Failed to get status for package '%s'.", argv[i + 2]);
                        }
                        rem_ret = handle_remove(argv[i + 2]);
                        if (rem_ret == 0) {
                            printf("Successfully removed packages:\n%s\n", argv[i + 2]);
                        } else if (rem_ret != -2) {
                            cli_failed = 1;
                            printf("Failed to remove package: %s\n", argv[i + 2]);
                        }
                        i += 2;
                    } else {
                        cli_failed = 1;
                        utility_log_verbose("Error: -s/--status with -r requires a package name.");
                    }
                } else {
                    int ret = handle_status(argv[i + 1]);
                    if (ret != -2 && ret != 0) {
                        cli_failed = 1;
                        utility_log_verbose("Error: Failed to get status for package '%s'.", argv[i + 1]);
                    }
                    i++;
                }
            } else {
                cli_failed = 1;
                utility_log_verbose("Error: -s/--status requires a package name.");
            }
        } else if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "--list-files") == 0 || strcmp(argv[i], "list-files") == 0) {
            if (i + 1 < argc) {
                handle_list_files(argv[i + 1]);
                i++;
            } else {
                cli_failed = 1;
                utility_log_verbose("Error: -L/--list-files requires a package name.");
            }
        } else if (strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--search") == 0) {
            if (i + 1 < argc) {
                handle_search(argv[i + 1]);
                i++;
            } else {
                cli_failed = 1;
                utility_log_verbose("Error: -S/--search requires a file path pattern.");
            }
        } else if (strcmp(argv[i], "--print-config") == 0) {
            handle_print_config();
        } else if (strcmp(argv[i], "--print-autopool") == 0) {
            handle_print_autopool();
        } else if (strcmp(argv[i], "--rebuild-autocomplete") == 0) {
            handle_update_pkglist();
        } else if (strcmp(argv[i], "--print-config-file") == 0) {
            handle_print_config_file();
        } else if (strcmp(argv[i], "--print-pkglist-file") == 0) {
            handle_print_pkglist_file();
        } else if (strcmp(argv[i], "search") == 0) {
            while (i + 1 < argc && consume_target_arg(argc, argv, &i)) {
                /* Skip --target before search pattern */
            }
            if (i + 1 < argc && argv[i + 1][0] != '-') {
#ifdef ENABLE_CPP_FFI
                utility_repo_search(argv[i + 1]);
#else
                printf("Notice: Repository search requires a C++ build with networking enabled.\n");
                printf("Rebuild with 'make all' to enable this feature.\n");
#endif
                i++;
            } else {
                printf("Error: Search command requires a pattern (e.g., 'runepkg search <pattern>').\n");
                cli_failed = 1;
            }
        } else if (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--build") == 0 || strcmp(argv[i], "build") == 0) {
            const char *src_arg = ".";
            const char *out = NULL;
            const char *src = NULL;

            while (i + 1 < argc && consume_target_arg(argc, argv, &i)) {
                /* Skip --target before build source directory */
            }
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                src_arg = argv[i + 1];
                i++;
                while (i + 1 < argc && consume_target_arg(argc, argv, &i)) {
                    /* Skip --target between build source and output */
                }
                if (i + 1 < argc && argv[i + 1][0] != '-') {
                    out = argv[i + 1];
                    i++;
                }
            }

            src = utility_util_resolve_build_target(src_arg, g_build_dir);

            if (src) {
                if (utility_util_is_directory(src)) {
                    handle_build(src, out);
                } else {
                    fprintf(stderr, "\033[1;31mError:\033[0m '%s' is not a directory. Local build requires a directory.\n", src);
                    cli_failed = 1;
                }
            } else {
                handle_build(NULL, NULL);
            }
        } else if (strcmp(argv[i], "download-only") == 0) {
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            if (pkg_count <= 0) {
                printf("Error: Download-only command requires a package name.\n");
                cli_failed = 1;
            } else {
#ifdef ENABLE_CPP_FFI
                int old_force = g_force_mode;
                g_force_mode = 1;
                if (utility_repo_download_multiple(pkgs, pkg_count, 0) != 0) {
                    cli_failed = 1;
                }
                g_force_mode = old_force;
#else
                printf("Notice: Repository downloads require a C++ build with networking enabled.\n");
                printf("Rebuild with 'make all' to enable this feature.\n");
#endif
            }
        } else if (strcmp(argv[i], "download-build-depends") == 0) {
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            if (pkg_count <= 0) {
                printf("Error: Download-build-depends command requires a package name.\n");
                cli_failed = 1;
            } else {
#ifdef ENABLE_CPP_FFI
                int old_force = g_force_mode;
                g_force_mode = 1;
                if (utility_repo_build_depends_download_multiple(pkgs, pkg_count) != 0) {
                    cli_failed = 1;
                }
                g_force_mode = old_force;
#else
                printf("Notice: Repository downloads require a C++ build with networking enabled.\n");
                printf("Rebuild with 'make all' to enable this feature.\n");
#endif
            }
        } else if (strcmp(argv[i], "download-depends") == 0) {
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            if (pkg_count <= 0) {
                printf("Error: Download-depends command requires a package name.\n");
                cli_failed = 1;
            } else {
#ifdef ENABLE_CPP_FFI
                int old_force = g_force_mode;
                g_force_mode = 1;
                if (utility_repo_download_multiple(pkgs, pkg_count, 1) != 0) {
                    cli_failed = 1;
                }
                g_force_mode = old_force;
#else
                printf("Notice: Repository downloads require a C++ build with networking enabled.\n");
                printf("Rebuild with 'make all' to enable this feature.\n");
#endif
            }
        } else if (strcmp(argv[i], "depends") == 0 || strcmp(argv[i], "resolve-tree") == 0) {
            const char *cmd_name = argv[i];
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            int p;
            if (pkg_count <= 0) {
                printf("Error: %s requires a package name.\n", cmd_name);
                cli_failed = 1;
            } else {
                for (p = 0; p < pkg_count; p++) {
                    if (handle_resolve_tree(pkgs[p]) != 0) {
                        cli_failed = 1;
                    }
                }
            }
        } else if (strcmp(argv[i], "build-depends") == 0 || strcmp(argv[i], "resolve-build-tree") == 0) {
            const char *cmd_name = argv[i];
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            int p;
            if (pkg_count <= 0) {
                printf("Error: %s requires a package name.\n", cmd_name);
                cli_failed = 1;
            } else {
                for (p = 0; p < pkg_count; p++) {
                    if (handle_resolve_build_tree(pkgs[p]) != 0) {
                        cli_failed = 1;
                    }
                }
            }
        } else if (strcmp(argv[i], "cross-depends") == 0 || strcmp(argv[i], "resolve-cross-tree") == 0) {
            const char *cmd_name = argv[i];
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            int p;
            if (pkg_count <= 0) {
                printf("Error: %s requires a package name.\n", cmd_name);
                cli_failed = 1;
            } else {
                for (p = 0; p < pkg_count; p++) {
                    if (handle_resolve_cross_tree(pkgs[p]) != 0) {
                        cli_failed = 1;
                    }
                }
            }
        } else if (strcmp(argv[i], "verify") == 0) {
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            int p;
            if (pkg_count <= 0) {
                printf("Error: verify command requires a package name.\n");
                cli_failed = 1;
            } else {
                for (p = 0; p < pkg_count; p++) {
                    handle_verify_package(pkgs[p]);
                }
            }
        } else if (strcmp(argv[i], "update") == 0) {
            utility_update();
        } else if (strcmp(argv[i], "sync") == 0) {
            TransactionContext tx_ctx;
            if (utility_fsm_init(&tx_ctx, "sync", "1.0") == 0) {
                step_prepare(&tx_ctx);
                utility_fsm_transition(&tx_ctx, UTILITY_STATE_COMMITTING);
            }
            if (utility_host_sync() == 0) {
                printf("Host synchronization successful.\n");
                step_commit(&tx_ctx);
                utility_fsm_transition(&tx_ctx, UTILITY_STATE_CLEANUP);
            } else {
                cli_failed = 1;
                printf("Host synchronization failed.\n");
                utility_fsm_transition(&tx_ctx, UTILITY_STATE_ROLLBACK);
            }
            step_cleanup(&tx_ctx);
        } else if (strcmp(argv[i], "transactions") == 0) {
            if (i + 1 < argc && strcmp(argv[i + 1], "list") == 0) {
                utility_fsm_list_transactions();
                i++;
            } else if (i + 1 < argc && strcmp(argv[i + 1], "inspect") == 0) {
                if (i + 2 < argc) {
                    utility_fsm_inspect_transaction(argv[i + 2]);
                    i += 2;
                } else {
                    printf("Error: transactions inspect requires a log filename or timestamp.\n");
                    cli_failed = 1;
                    i++;
                }
            } else {
                int rec = utility_fsm_recover_orphaned_transactions();
                printf("Transaction log directory: %s\n", g_log_dir ? g_log_dir : "/var/lib/runepkg/log");
                if (rec > 0) {
                    printf("Audit complete: Recovered and cleaned %d orphaned transaction workspaces.\n", rec);
                } else {
                    printf("Audit complete: System transaction state is clean.\n");
                }
            }
        } else if (strcmp(argv[i], "upgrade") == 0) {
#ifdef ENABLE_CPP_FFI
            utility_upgrade();
#else
            printf("Notice: Automatic upgrades require a C++ build with networking enabled.\n");
            printf("Rebuild with 'make all' to enable this feature.\n");
#endif
        } else if (strcmp(argv[i], "info") == 0) {
            const char *pkgs[MAX_COLLECTED_PKGS];
            int pkg_count = collect_pkg_args(argc, argv, &i, pkgs, MAX_COLLECTED_PKGS);
            int p;
            if (pkg_count <= 0) {
                printf("Error: info command requires a package name.\n");
                cli_failed = 1;
            } else {
                for (p = 0; p < pkg_count; p++) {
#ifdef ENABLE_CPP_FFI
                    if (utility_repo_info(pkgs[p]) != 0) {
                        cli_failed = 1;
                    }
#else
                    printf("Notice: Repository information requires a C++ build with networking enabled.\n");
                    printf("Rebuild with 'make all' to enable this feature.\n");
#endif
                }
            }
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0 ||
                   strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--force") == 0 ||
                   strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--debug") == 0) {
            /* Already handled in parse_cli_plan */
        } else {
            cli_failed = 1;
            fprintf(stderr, "\033[1;31mError:\033[0m Unknown argument or command: %s\n", argv[i]);
            break;
        }

        fflush(stdout);
        fflush(stderr);
    }

    utility_cleanup();
    return cli_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

#if defined(UTILITY_STANDALONE_BUILD) || defined(RUNEPKG_STANDALONE_BUILD)
int main(int argc, char *argv[]) {
    return utility_main(argc, argv);
}
#endif
