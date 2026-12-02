#include "exec_util.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CP_SCAN_MAX_BYTES (512 * 1024)

static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
    }
    return (long long)time(NULL) * 1000LL;
}

static void reset_child_signals(void) {
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
}

static void exec_android_bin(const char *const argv[]) {
    if (!argv || !argv[0]) _exit(127);

    reset_child_signals();

    if (argv[0][0] == '/') {
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }

    char path[256];
    snprintf(path, sizeof(path), "/system/bin/%s", argv[0]);
    execv(path, (char *const *)argv);

    snprintf(path, sizeof(path), "/vendor/bin/%s", argv[0]);
    execv(path, (char *const *)argv);

    execvp(argv[0], (char *const *)argv);
    _exit(127);
}

static void set_cloexec(int fd) {
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFD);
        if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
}

static void set_nonblock(int fd) {
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFL);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static int reap_child_deadline(pid_t pid, long long deadline_ms, bool force_terminate) {
    int status = 0;

    if (force_terminate) {
        kill(pid, SIGTERM);
        long long term_end = monotonic_ms() + 100;
        if (term_end < deadline_ms) deadline_ms = term_end;
    }

    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            return -1;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }

        long long now = monotonic_ms();
        if (now >= deadline_ms) {
            break;
        }
        struct timespec ts = {0, 15000000L}; /* 15ms */
        nanosleep(&ts, NULL);
    }

    /* Escalate to SIGKILL if child refused to exit before deadline */
    kill(pid, SIGKILL);
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) break;
    }
    return -1;
}

int cp_exec_capture_timeout(const char *const argv[], char *out_buf, size_t out_sz, int timeout_ms) {
    if (!out_buf || out_sz == 0) return -1;
    out_buf[0] = '\0';
    if (timeout_ms <= 0) timeout_ms = CP_EXEC_DEFAULT_TIMEOUT_MS;

    int fds[2];
    if (pipe(fds) != 0) return -1;
    set_cloexec(fds[0]);
    set_cloexec(fds[1]);

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }

    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        exec_android_bin(argv);
    }

    close(fds[1]);
    set_nonblock(fds[0]);

    long long deadline = monotonic_ms() + timeout_ms;
    size_t total = 0;
    bool timed_out = false;
    bool buffer_full = false;

    for (;;) {
        if (total + 1 >= out_sz) {
            buffer_full = true;
            break;
        }
        long long rem = deadline - monotonic_ms();
        if (rem <= 0) {
            timed_out = true;
            break;
        }

        struct pollfd pfd;
        pfd.fd = fds[0];
        pfd.events = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1, (int)(rem > 200 ? 200 : rem));
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        ssize_t n = read(fds[0], out_buf + total, out_sz - 1 - total);
        if (n > 0) {
            total += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            continue;
        } else {
            break;
        }
    }

    out_buf[total] = '\0';
    close(fds[0]);

    int rc = reap_child_deadline(pid, deadline, timed_out || buffer_full);
    return timed_out ? -1 : rc;
}

int cp_exec_capture(const char *const argv[], char *out_buf, size_t out_sz) {
    return cp_exec_capture_timeout(argv, out_buf, out_sz, CP_EXEC_DEFAULT_TIMEOUT_MS);
}

int cp_exec_scan_lines(const char *const argv[], cp_line_cb_t cb, void *ctx, int timeout_ms) {
    if (!argv || !argv[0] || !cb) return -1;
    if (timeout_ms <= 0) timeout_ms = CP_EXEC_DEFAULT_TIMEOUT_MS;

    int fds[2];
    if (pipe(fds) != 0) return -1;
    set_cloexec(fds[0]);
    set_cloexec(fds[1]);

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }

    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        exec_android_bin(argv);
    }

    close(fds[1]);
    set_nonblock(fds[0]);

    long long deadline = monotonic_ms() + timeout_ms;
    char rbuf[4096];
    char line[1024];
    size_t line_len = 0;
    size_t total_read = 0;
    bool stopped_early = false;
    bool timed_out = false;
    bool capped = false;

    for (;;) {
        long long rem = deadline - monotonic_ms();
        if (rem <= 0) {
            timed_out = true;
            break;
        }

        struct pollfd pfd;
        pfd.fd = fds[0];
        pfd.events = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1, (int)(rem > 200 ? 200 : rem));
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        ssize_t n = read(fds[0], rbuf, sizeof(rbuf));
        if (n > 0) {
            total_read += (size_t)n;
            for (ssize_t i = 0; i < n; i++) {
                char c = rbuf[i];
                if (c == '\n') {
                    line[line_len] = '\0';
                    if (cb(line, ctx) != 0) {
                        stopped_early = true;
                        break;
                    }
                    line_len = 0;
                } else if (c != '\r') {
                    if (line_len + 1 < sizeof(line)) {
                        line[line_len++] = c;
                    }
                }
            }
            if (stopped_early) break;
            if (total_read >= CP_SCAN_MAX_BYTES) {
                capped = true;
                break;
            }
        } else if (n == 0) {
            if (line_len > 0) {
                line[line_len] = '\0';
                if (cb(line, ctx) != 0) {
                    stopped_early = true;
                }
            }
            break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            continue;
        } else {
            break;
        }
    }

    close(fds[0]);
    int rc = reap_child_deadline(pid, deadline, stopped_early || timed_out || capped);

    if (stopped_early) return 1;
    if (timed_out) return -1;
    return (rc == 0) ? 0 : -1;
}

typedef struct {
    const char *needle1;
    const char *needle2;
    char *out;
    size_t out_sz;
    int found;
} match_ctx_t;

static int match_line_cb(const char *line, void *vctx) {
    match_ctx_t *ctx = (match_ctx_t *)vctx;
    if ((ctx->needle1 && strstr(line, ctx->needle1) != NULL) ||
        (ctx->needle2 && strstr(line, ctx->needle2) != NULL)) {
        snprintf(ctx->out, ctx->out_sz, "%s", line);
        ctx->found = 1;
        return 1;
    }
    return 0;
}

int cp_exec_capture_match(const char *const argv[], const char *needle1, const char *needle2,
                          char *line_buf, size_t line_sz) {
    if (!line_buf || line_sz == 0) return -1;
    line_buf[0] = '\0';

    match_ctx_t ctx;
    ctx.needle1 = needle1;
    ctx.needle2 = needle2;
    ctx.out = line_buf;
    ctx.out_sz = line_sz;
    ctx.found = 0;

    int r = cp_exec_scan_lines(argv, match_line_cb, &ctx, CP_EXEC_DEFAULT_TIMEOUT_MS);
    return (r == 1 && ctx.found) ? 0 : -1;
}

int cp_exec_status_timeout(const char *const argv[], int timeout_ms) {
    if (!argv || !argv[0]) return -1;
    if (timeout_ms <= 0) timeout_ms = CP_EXEC_DEFAULT_TIMEOUT_MS;

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        exec_android_bin(argv);
    }
    return reap_child_deadline(pid, monotonic_ms() + timeout_ms, false);
}

int cp_exec_status(const char *const argv[]) {
    return cp_exec_status_timeout(argv, CP_EXEC_DEFAULT_TIMEOUT_MS);
}
