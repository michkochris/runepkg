/******************************************************************************
- Filename:    utility_exec.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Isolated host-shell subprocess execution helpers for upper layers
               (omnivault / runepkg). Excluded from pure Layer 0 libarchutils.a
               so Layer 0 never shells out to external binaries.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_portable.h"
#include "utility_utilities.h"
#ifdef ENABLE_CPP_FFI
#include "runepkg_ffi.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <signal.h>
#include <sys/wait.h>

extern float utility_util_get_load_factor(void);

static const char *ELDER_FUTHARK[] = {
    "\xE1\x9A\xA0", "\xE1\x9A\xA2", "\xE1\x9A\xA6", "\xE1\x9A\xA8",
    "\xE1\x9A\xB1", "\xE1\x9A\xB2", "\xE1\x9A\xB7", "\xE1\x9A\xB9",
    "\xE1\x9A\xBA", "\xE1\x9A\xBE", "\xE1\x9B\x81", "\xE1\x9B\x83",
    "\xE1\x9B\x87", "\xE1\x9B\x88", "\xE1\x9B\x89", "\xE1\x9B\x8A",
    "\xE1\x9B\x8F", "\xE1\x9B\x92", "\xE1\x9B\x96", "\xE1\x9B\x97",
    "\xE1\x9B\x9A", "\xE1\x9B\x9C", "\xE1\x9B\x9E", "\xE1\x9B\x9F"
};

static void render_telemetry_bar(const char *command_path, float load_factor, int elapsed_sec) {
    int bar_width = 20;
    float fraction = load_factor;
    int pos, i;
    const char *gauge_color;
    char cmd_name[21];
    const char *base;

    if (!isatty(STDOUT_FILENO)) return;

    if (fraction > 1.0f) fraction = 1.0f;
    if (fraction < 0.0f) fraction = 0.0f;

    pos = (int)(bar_width * fraction);
    gauge_color = (load_factor > 0.85f) ? "\033[1;31m" : "\033[1;32m";

    base = strrchr(command_path, '/');
    if (base) base++;
    else base = command_path;

    strncpy(cmd_name, base, 20);
    cmd_name[20] = '\0';

    printf("\r\033[K  \033[1;34m->\033[0m \033[1;36m%-20s\033[0m [%s", cmd_name, gauge_color);
    for (i = 0; i < bar_width; i++) {
        if (i < pos) printf("%s", ELDER_FUTHARK[i % 24]);
        else printf(".");
    }
    printf("\033[0m] %02d:%02d | L: %.2f", elapsed_sec / 60, elapsed_sec % 60, load_factor);
    fflush(stdout);
}

int utility_util_execute_command(const char *command_path, char *const argv[]) {
    float max_load = 0.85f;
    pid_t pid;

    while (1) {
        float current_load = utility_util_get_load_factor();
        if (current_load < 0 || current_load < max_load) break;

        utility_util_log_verbose("System load too high (%.2f > %.2f). Throttling...\n", current_load, max_load);
        sleep(5);
    }

    utility_util_log_debug("Executing command: %s\n", command_path);
    pid = fork();

    if (pid == -1) {
        perror("Failed to fork process");
        return -1;
    } else if (pid == 0) {
        execvp(argv[0], argv);
        perror("Failed to execute command");
        _exit(1);
    } else {
        int status;
        if (waitpid(pid, &status, 0) == -1) {
            perror("Failed to wait for child process");
            return -1;
        }
        if (WIFEXITED(status)) {
            if (WEXITSTATUS(status) == 0) {
                utility_util_log_debug("Command '%s' succeeded.\n", command_path);
                return 0;
            } else {
                utility_util_error("Command exited with non-zero status: %d\n", WEXITSTATUS(status));
                fprintf(stderr, "  Command: %s\n", command_path);
                return WEXITSTATUS(status);
            }
        } else if (WIFSIGNALED(status)) {
            utility_util_error("Command terminated by signal: %d\n", WTERMSIG(status));
            fprintf(stderr, "  Command: %s\n", command_path);
            return -1;
        }
    }
    return -1;
}

int utility_util_execute_command_to_file(const char *command_path, char *const argv[], const char *log_path) {
    pid_t pid;
    float max_load = 0.85f;
    time_t start_time;
    int status;

    while (1) {
        float current_load = utility_util_get_load_factor();
        if (current_load < 0 || current_load < max_load) break;
        utility_util_log_verbose("System load too high (%.2f > %.2f). Throttling...\n", current_load, max_load);
        sleep(5);
    }

    start_time = time(NULL);
    pid = fork();

    if (pid == -1) {
        perror("Failed to fork process");
        return -1;
    } else if (pid == 0) {
        int fd;
        fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd != -1) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            close(fd);
        }
        execvp(argv[0], argv);
        perror("Failed to execute command");
        _exit(1);
    } else {
        int is_paused = 0;
        while (waitpid(pid, &status, WNOHANG) == 0) {
            float current_load = utility_util_get_load_factor();
            int elapsed = (int)(time(NULL) - start_time);

            if (current_load > 0.85f && !is_paused) {
                kill(pid, SIGSTOP);
                is_paused = 1;
            } else if (current_load < 0.70f && is_paused) {
                kill(pid, SIGCONT);
                is_paused = 0;
            }

            render_telemetry_bar(command_path, current_load, elapsed);
            if (is_paused) {
                printf(" \033[1;33m[THROTTLED]\033[0m");
                fflush(stdout);
            }

            { struct timespec req; req.tv_sec = 0; req.tv_nsec = 500000000L; nanosleep(&req, NULL); }
        }

        if (is_paused) kill(pid, SIGCONT);

        printf("\r\033[K");
        fflush(stdout);

        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return -1;
    }
    return -1;
}

int utility_util_execute_command_telemetry(const char *command_path, char *const argv[], const char *log_path) {
    return utility_util_execute_command_to_file(command_path, argv, log_path);
}

int utility_util_execute_command_sandbox(const char *command_path, char *const argv[]) {
    pid_t pid;
    (void)command_path;
    pid = fork();
    if (pid == -1) return -1;
    else if (pid == 0) {
#ifdef ENABLE_CPP_FFI
        if (utility_security_is_root()) utility_security_drop_privileges_for_worker("_apt");
#endif
        execvp(argv[0], argv);
        _exit(1);
    } else {
        int status;
        waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
}

int utility_util_execute_command_sandbox_to_file(const char *command_path, char *const argv[], const char *log_path) {
    pid_t pid;
    (void)command_path;
    pid = fork();
    if (pid == -1) return -1;
    else if (pid == 0) {
        int fd;
#ifdef ENABLE_CPP_FFI
        if (utility_security_is_root()) utility_security_drop_privileges_for_worker("_apt");
#endif
        fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd != -1) { dup2(fd, STDOUT_FILENO); dup2(fd, STDERR_FILENO); close(fd); }
        execvp(argv[0], argv);
        _exit(1);
    } else {
        int status;
        waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
}

int utility_util_execute_command_silent(const char *command_path, char *const argv[]) {
    pid_t pid;
    utility_util_log_debug("Executing silent command: %s\n", command_path);
    pid = fork();

    if (pid == -1) {
        perror("Failed to fork process");
        return -1;
    } else if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull != -1) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }

        execvp(argv[0], argv);
        _exit(1);
    } else {
        int status;
        if (waitpid(pid, &status, 0) == -1) {
            perror("Failed to wait for child process");
            return -1;
        }
        if (WIFEXITED(status)) {
            return WEXITSTATUS(status);
        }
    }
    return -1;
}
