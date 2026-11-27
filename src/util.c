#include "tmp.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

uint64_t clock_millis(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
void *xmalloc(size_t size) {
    void *p = calloc(1, size ? size : 1);
    if (!p) { perror("tmp: out of memory"); exit(1); }
    return p;
}
char *xstrdup(const char *text) {
    return strdup(text ? text : "");
}
char *sformat(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *result = NULL;
    if (vasprintf(&result, fmt, ap) < 0) result = xstrdup("");
    va_end(ap);
    return result;
}
char *home_path(const char *name) {
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";
    return sformat("%s/%s", home, name);
}
char *music_path(const Config *config) {
    const char *env = getenv("TMP_MUSIC");
    if (!env || !*env) env = config && config->music_directory
        ? config->music_directory : "~/Music";
    if (env && *env == '/' ) return xstrdup(env);
    if (env && env[0] == '~' && env[1] == '/') return home_path(env + 2);
    if (env && *env) {
        char *cwd = getcwd(NULL, 0);
        char *path = sformat("%s/%s", cwd ? cwd : ".", env);
        free(cwd);
        return path;
    }
    return home_path("Music");
}
char *path_join(const char *a, const char *b) { return sformat("%s/%s", a, b); }
char *read_text(const char *path, size_t max) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *out = xmalloc(max + 1);
    size_t n = fread(out, 1, max, f);
    out[n] = '\0';
    fclose(f);
    return out;
}
int write_private(const char *path, const char *bytes) {
    char *tmp = sformat("%s.tmp.%ld", path, (long)getpid());
    int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) { free(tmp); return -1; }
    (void)fchmod(fd, 0600);
    size_t remaining = strlen(bytes);
    const char *at = bytes;
    int err = 0;
    while (remaining) {
        ssize_t n = write(fd, at, remaining);
        if (n <= 0) { err = -1; break; }
        remaining -= (size_t)n;
        at += n;
    }
    if (close(fd) < 0) err = -1;
    if (!err && rename(tmp, path) < 0) err = -1;
    if (err) unlink(tmp);
    free(tmp);
    return err;
}

bool have_command(const char *name) {
    char *paths = xstrdup(getenv("PATH") ? getenv("PATH") : "/usr/bin:/bin");
    bool found = false;
    char *save = NULL;
    for (char *part = strtok_r(paths, ":", &save); part; part = strtok_r(NULL, ":", &save)) {
        char *candidate = path_join(part, name);
        if (access(candidate, X_OK) == 0) found = true;
        free(candidate);
        if (found) break;
    }
    free(paths);
    return found;
}

/* Capture binary data from a subprocess without invoking a shell. */
int run_capture(char *const argv[], unsigned char **bytes, size_t *length, int timeout, size_t max) {
    *bytes = NULL; *length = 0;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        dup2(fds[1], STDOUT_FILENO);
        if (null >= 0) { dup2(null, STDIN_FILENO); dup2(null, STDERR_FILENO); close(null); }
        close(fds[0]); close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    unsigned char *buf = xmalloc(4096);
    size_t used = 0, cap = 4096;
    bool done = false;
    uint64_t deadline = clock_millis() + (uint64_t)timeout;
    while (!done && clock_millis() < deadline) {
        struct pollfd pfd = { .fd = fds[0], .events = POLLIN | POLLHUP };
        int remaining = (int)(deadline - clock_millis());
        if (remaining < 0) remaining = 0;
        int result = poll(&pfd, 1, remaining < 150 ? remaining : 150);
        if (result < 0) { if (errno == EINTR) continue; break; }
        if (!result) continue;
        if (pfd.revents & (POLLIN | POLLHUP)) {
            unsigned char chunk[8192];
            ssize_t n = read(fds[0], chunk, sizeof(chunk));
            if (n == 0) { done = true; break; }
            if (n < 0) { if (errno == EINTR) continue; break; }
            if (used + (size_t)n > max) break;
            if (used + (size_t)n + 1 > cap) {
                cap = (used + (size_t)n + 1) * 2;
                unsigned char *next = realloc(buf, cap);
                if (!next) break;
                buf = next;
            }
            memcpy(buf + used, chunk, (size_t)n);
            used += (size_t)n;
        }
    }
    close(fds[0]);
    int status = 0;
    if (!done) kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!done || !WIFEXITED(status) || WEXITSTATUS(status)) { free(buf); return -1; }
    buf[used] = 0;
    *bytes = buf; *length = used;
    return 0;
}
void free_track(Track *t) {
    free(t->title); free(t->artist); free(t->album); free(t->path); free(t->id);
    memset(t, 0, sizeof(*t));
}
void free_library(Library *l) {
    if (!l) return;
    for (size_t i = 0; i < l->len; ++i) free_track(&l->items[i]);
    free(l->items);
    free(l);
}
void library_add(Library *l, Track t) {
    if (l->len == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 128;
        Track *next = realloc(l->items, l->cap * sizeof(Track));
        if (!next) { free_track(&t); return; }
        l->items = next;
    }
    l->items[l->len++] = t;
}
char *time_string(double seconds) {
    unsigned n = seconds > 0 && seconds < 10000000 ? (unsigned)seconds : 0;
    return sformat("%u:%02u", n / 60, n % 60);
}
