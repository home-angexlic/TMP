#include "tmp.h"
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static char *capture_text(char *const argv[]) {
    unsigned char *bytes = NULL; size_t len = 0;
    if (run_capture(argv, &bytes, &len, 2500, 256 * 1024) != 0) return NULL;
    return (char *)bytes;
}
static char *audio_monitor(void) {
    char *inputs[] = {"pactl", "--format=json", "list", "sink-inputs", NULL};
    char *sinks[] = {"pactl", "list", "short", "sinks", NULL};
    char *sources[] = {"pactl", "list", "short", "sources", NULL};
    char *default_args[] = {"pactl", "get-default-sink", NULL};
    char *list = capture_text(sinks);
    char *sink = NULL;
    char *all_inputs = capture_text(inputs);
    if (all_inputs && list) {
        json_object *root = json_tokener_parse(all_inputs);
        if (root && json_object_is_type(root, json_type_array)) {
            size_t n = json_object_array_length(root);
            for (size_t i = 0; i < n; ++i) {
                json_object *item = json_object_array_get_idx(root, i), *props = NULL, *id = NULL, *sid = NULL;
                if (!json_object_object_get_ex(item, "properties", &props) ||
                    !json_object_object_get_ex(props, "application.process.id", &id) ||
                    !json_object_object_get_ex(item, "sink", &sid)) continue;
                // Prefer the sink used by this TMP instance's mpv child.
                const char *pid = json_object_get_string(id);
                const char *want = getenv("TMP_MPV_PID");
                if (!want || strcmp(pid, want)) continue;
                char *save = NULL;
                for (char *line = strtok_r(list, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                    unsigned idnum = 0; char name[256] = {0};
                    if (sscanf(line, "%u %255s", &idnum, name) == 2 && idnum == (unsigned)json_object_get_int(sid)) {
                        sink = xstrdup(name); break;
                    }
                }
                if (sink) break;
            }
        }
        if (root) json_object_put(root);
    }
    free(all_inputs); free(list);
    if (!sink) {
        sink = capture_text(default_args);
        if (sink) sink[strcspn(sink, "\r\n")] = 0;
    }
    if (!sink || !*sink) { free(sink); return NULL; }
    char *monitor = sformat("%s.monitor", sink);
    free(sink);
    char *available = capture_text(sources);
    bool found = false;
    if (available) {
        char *save = NULL;
        for (char *line = strtok_r(available, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            unsigned no; char name[512];
            if (sscanf(line, "%u %511s", &no, name) == 2 && !strcmp(name, monitor)) found = true;
        }
    }
    free(available);
    if (!found) { free(monitor); return NULL; }
    return monitor;
}
static void stop_cava(Cava *c) {
    if (c->pid > 0) {
        kill(c->pid, SIGTERM);
        waitpid(c->pid, NULL, 0);
        c->pid = -1;
    }
    if (c->outfd >= 0) { close(c->outfd); c->outfd = -1; }
    if (c->config_path) { unlink(c->config_path); free(c->config_path); c->config_path = NULL; }
    pthread_mutex_lock(&c->mutex);
    memset(c->bars, 0, sizeof c->bars); c->count = 0;
    pthread_mutex_unlock(&c->mutex);
}
static void start_cava(Cava *c, const char *monitor) {
    stop_cava(c);
    if (!monitor) return;
    char template[] = "/tmp/tmp-cava-XXXXXX";
    int config = mkstemp(template);
    if (config < 0) return;
    c->config_path = xstrdup(template);
    char *settings = sformat(
        "[general]\nbars = 64\nframerate = 20\n[input]\nmethod = pulse\nsource = %s\n"
        "[output]\nmethod = raw\nraw_target = /dev/stdout\ndata_format = ascii\n"
        "ascii_max_range = 40\nbar_delimiter = 59\nframe_delimiter = 10\n", monitor);
    (void)write(config, settings, strlen(settings));
    close(config); free(settings);
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return; }
    if (!pid) {
        int null = open("/dev/null", O_RDWR);
        dup2(fds[1], STDOUT_FILENO);
        if (null >= 0) { dup2(null, STDERR_FILENO); dup2(null, STDIN_FILENO); close(null); }
        close(fds[0]); close(fds[1]);
        execlp("cava", "cava", "-p", c->config_path, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    c->pid = pid; c->outfd = fds[0];
}
static void update_bars(Cava *c, const char *line) {
    unsigned char values[64] = {0};
    size_t count = 0;
    char *copy = xstrdup(line), *save = NULL;
    for (char *token = strtok_r(copy, ";", &save); token && count < 64; token = strtok_r(NULL, ";", &save)) {
        int v = atoi(token);
        if (v < 0) v = 0;
        if (v > 40) v = 40;
        values[count++] = (unsigned char)v;
    }
    free(copy);
    if (!count) return;
    pthread_mutex_lock(&c->mutex);
    memcpy(c->bars, values, count); c->count = count;
    pthread_mutex_unlock(&c->mutex);
}
static void *cava_loop(void *arg) {
    Cava *c = arg;
    char *source = NULL;
    uint64_t checked = 0;
    char line[8192]; size_t used = 0;
    while (atomic_load(&c->running)) {
        if (clock_millis() - checked > 2500) {
            char *new_source = audio_monitor();
            if ((!source && new_source) || (source && !new_source) ||
                (source && new_source && strcmp(source, new_source))) {
                start_cava(c, new_source);
                free(source); source = new_source;
                used = 0;
            } else free(new_source);
            checked = clock_millis();
        }
        if (c->outfd < 0) { usleep(100000); continue; }
        struct pollfd pfd = { .fd = c->outfd, .events = POLLIN };
        int rc = poll(&pfd, 1, 100);
        if (rc <= 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP)) { stop_cava(c); continue; }
        char buffer[2048];
        ssize_t n = read(c->outfd, buffer, sizeof buffer);
        if (n <= 0) { stop_cava(c); continue; }
        for (ssize_t i = 0; i < n; i++) {
            if (buffer[i] == '\n') { line[used] = '\0'; update_bars(c, line); used = 0; }
            else if (used + 1 < sizeof line) line[used++] = buffer[i];
            else used = 0;
        }
    }
    stop_cava(c);
    free(source);
    return NULL;
}
bool cava_start(Cava *c) {
    memset(c, 0, sizeof *c);
    c->pid = -1; c->outfd = -1;
    pthread_mutex_init(&c->mutex, NULL);
    c->installed = have_command("cava") && have_command("pactl");
    if (!c->installed) return false;
    atomic_store(&c->running, true);
    if (pthread_create(&c->thread, NULL, cava_loop, c) != 0) {
        atomic_store(&c->running, false); return false;
    }
    return true;
}
void cava_stop(Cava *c) {
    if (atomic_exchange(&c->running, false)) pthread_join(c->thread, NULL);
    pthread_mutex_destroy(&c->mutex);
}
