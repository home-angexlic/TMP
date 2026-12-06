#include "tmp.h"
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <ctype.h>
#include <limits.h>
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
static char *default_sink(void) {
    char *args[] = {"pactl", "get-default-sink", NULL};
    char *sink = capture_text(args);
    if (!sink) return NULL;
    sink[strcspn(sink, "\r\n")] = 0;
    if (!*sink || strchr(sink, ' ') || strchr(sink, '\t')) {
        free(sink);
        return NULL;
    }
    return sink;
}
static long module_number(const char *text) {
    if (!text) return -1;
    char *end = NULL;
    errno = 0;
    long id = strtol(text, &end, 10);
    if (errno || end == text || id < 0) return -1;
    while (*end && isspace((unsigned char)*end)) end++;
    return *end ? -1 : id;
}
static void unload_route(Cava *c) {
    if (c->module_id >= 0) {
        char id[32];
        snprintf(id, sizeof id, "%ld", c->module_id);
        char *args[] = {"pactl", "unload-module", id, NULL};
        char *result = capture_text(args);
        free(result);
        c->module_id = -1;
    }
}
static bool monitor_exists(const char *monitor) {
    char *args[] = {"pactl", "list", "short", "sources", NULL};
    char *sources = capture_text(args);
    if (!sources) return false;
    bool found = false;
    char *save = NULL;
    for (char *line = strtok_r(sources, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        unsigned number = 0;
        char name[192];
        if (sscanf(line, "%u %191s", &number, name) == 2 && !strcmp(name, monitor)) {
            found = true;
            break;
        }
    }
    free(sources);
    return found;
}
static bool prepare_route(Cava *c) {
    c->output_sink = default_sink();
    if (!c->output_sink) return false;
    snprintf(c->sink_name, sizeof c->sink_name, "tmp_visual_%ld", (long)getpid());
    snprintf(c->monitor_name, sizeof c->monitor_name, "%s.monitor", c->sink_name);
    char *master = sformat("master=%s", c->output_sink);
    char *name = sformat("sink_name=%s", c->sink_name);
    char *args[] = {"pactl", "load-module", "module-remap-sink", master, name, NULL};
    char *output = capture_text(args);
    c->module_id = module_number(output);
    free(master); free(name); free(output);
    if (c->module_id < 0) return false;
    char *now = default_sink();
    if (now && !strcmp(now, c->sink_name)) {
        char *restore[] = {"pactl", "set-default-sink", c->output_sink, NULL};
        free(capture_text(restore));
    }
    free(now);
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (monitor_exists(c->monitor_name)) return true;
        usleep(100000);
    }
    unload_route(c);
    return false;
}
static int mpv_stream_index(void) {
    const char *want = getenv("TMP_MPV_PID");
    if (!want || !*want) return -1;
    char *args[] = {"pactl", "--format=json", "list", "sink-inputs", NULL};
    char *bytes = capture_text(args);
    if (!bytes) return -1;
    json_object *root = json_tokener_parse(bytes);
    free(bytes);
    if (!root || !json_object_is_type(root, json_type_array)) {
        if (root) json_object_put(root);
        return -1;
    }
    int index = -1;
    size_t count = json_object_array_length(root);
    for (size_t i = 0; i < count; ++i) {
        json_object *stream = json_object_array_get_idx(root, i);
        json_object *properties = NULL, *pid = NULL, *number = NULL;
        if (!json_object_object_get_ex(stream, "properties", &properties) ||
            !json_object_object_get_ex(properties, "application.process.id", &pid) ||
            !json_object_object_get_ex(stream, "index", &number)) continue;
        const char *found = json_object_get_string(pid);
        if (found && !strcmp(found, want)) {
            index = json_object_get_int(number);
            break;
        }
    }
    json_object_put(root);
    return index;
}
static bool route_mpv(Cava *c, bool restore) {
    if (!c->output_sink || !c->sink_name[0]) return false;
    int index = mpv_stream_index();
    if (index < 0) return false;
    if (!restore && c->last_stream == (unsigned)index) return true;
    char stream[32];
    snprintf(stream, sizeof stream, "%d", index);
    char *args[] = {"pactl", "move-sink-input", stream,
                    restore ? c->output_sink : c->sink_name, NULL};
    char *result = capture_text(args);
    if (result && !restore) c->last_stream = (unsigned)index;
    bool ok = result != NULL;
    free(result);
    return ok;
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
        "[general]\nbars = 64\nframerate = 30\n[input]\nmethod = pulse\nsource = %s\n"
        "[output]\nmethod = raw\nraw_target = /dev/stdout\ndata_format = ascii\n"
        "ascii_max_range = 40\nbar_delimiter = 59\nframe_delimiter = 10\n"
        "[smoothing]\nnoise_reduction = 55\n", monitor);
    (void)write(config, settings, strlen(settings));
    close(config); free(settings);
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) { stop_cava(c); return; }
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
    const char *p = line;
    while (*p && count < 64) {
        char *end = NULL;
        long value = strtol(p, &end, 10);
        if (end == p) break;
        if (value < 0) value = 0;
        if (value > 40) value = 40;
        values[count++] = (unsigned char)value;
        if (*end != ';') break;
        p = end + 1;
    }
    if (!count) return;
    pthread_mutex_lock(&c->mutex);
    memcpy(c->bars, values, count);
    c->count = count;
    pthread_mutex_unlock(&c->mutex);
}
static void *cava_loop(void *arg) {
    Cava *c = arg;
    if (!prepare_route(c)) {
        free(c->output_sink);
        c->output_sink = NULL;
        atomic_store(&c->failed, true);
        return NULL;
    }
    atomic_store(&c->ready, true);
    start_cava(c, c->monitor_name);
    uint64_t last_route_attempt = 0, route_deadline = clock_millis() + 2000;
    uint64_t last_spawn = clock_millis();
    bool route_pending = true;
    char line[8192];
    size_t used = 0;
    while (atomic_load(&c->running)) {
        uint64_t now = clock_millis();
        if (atomic_exchange(&c->route_requested, false)) {
            route_pending = true;
            route_deadline = now + 8000;
            last_route_attempt = 0;
        }
        if (route_pending && now <= route_deadline &&
            (last_route_attempt == 0 || now - last_route_attempt >= 350)) {
            route_pending = !route_mpv(c, false);
            last_route_attempt = clock_millis();
        }
        if (now > route_deadline) route_pending = false;
        if (c->outfd < 0) {
            if (now - last_spawn > 5000) {
                start_cava(c, c->monitor_name);
                last_spawn = now;
            }
            usleep(100000);
            continue;
        }
        struct pollfd pfd = {.fd = c->outfd, .events = POLLIN};
        int rc = poll(&pfd, 1, 40);
        if (rc <= 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP)) { stop_cava(c); continue; }
        char buffer[2048];
        ssize_t n = read(c->outfd, buffer, sizeof buffer);
        if (n <= 0) { stop_cava(c); continue; }
        for (ssize_t i = 0; i < n; ++i) {
            if (buffer[i] == '\n') { line[used] = '\0'; update_bars(c, line); used = 0; }
            else if (used + 1 < sizeof line) line[used++] = buffer[i];
            else used = 0;
        }
    }
    stop_cava(c);
    route_mpv(c, true);
    unload_route(c);
    free(c->output_sink);
    c->output_sink = NULL;
    atomic_store(&c->ready, false);
    return NULL;
}
bool cava_start(Cava *c) {
    memset(c, 0, sizeof *c);
    c->pid = -1; c->outfd = -1; c->module_id = -1; c->last_stream = UINT_MAX;
    pthread_mutex_init(&c->mutex, NULL);
    c->installed = have_command("cava") && have_command("pactl");
    if (!c->installed) return false;
    atomic_store(&c->running, true);
    if (pthread_create(&c->thread, NULL, cava_loop, c) != 0) {
        atomic_store(&c->running, false);
        atomic_store(&c->failed, true);
        return false;
    }
    return true;
}
void cava_stop(Cava *c) {
    if (atomic_exchange(&c->running, false)) pthread_join(c->thread, NULL);
    pthread_mutex_destroy(&c->mutex);
}
