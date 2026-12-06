#include "tmp.h"
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static char *socket_dir;

static void send_command(Mpv *mpv, const char *command) {
    if (!atomic_load(&mpv->running) || mpv->sock < 0) return;
    pthread_mutex_lock(&mpv->write_lock);
    size_t size = strlen(command);
    size_t sent = 0;
    while (sent < size) {
        ssize_t n = send(mpv->sock, command + sent, size - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += (size_t)n;
    }
    if (sent == size) (void)send(mpv->sock, "\n", 1, MSG_NOSIGNAL);
    pthread_mutex_unlock(&mpv->write_lock);
}
static void reader_line(App *app, const char *line) {
    json_object *root = json_tokener_parse(line);
    if (!root) return;
    json_object *event = NULL, *name = NULL, *data = NULL;
    const char *which = json_object_object_get_ex(root, "event", &event) ? json_object_get_string(event) : "";
    Event *out = NULL;
    if (!strcmp(which, "property-change")) {
        const char *prop = json_object_object_get_ex(root, "name", &name) ? json_object_get_string(name) : "";
        json_object_object_get_ex(root, "data", &data);
        if (data && !json_object_is_type(data, json_type_null)) {
            if (!strcmp(prop, "time-pos") || !strcmp(prop, "duration") || !strcmp(prop, "volume")) {
                out = xmalloc(sizeof *out);
                out->type = !strcmp(prop, "time-pos") ? EV_POS : !strcmp(prop, "duration") ? EV_DUR : EV_VOL;
                out->data.number = json_object_get_double(data);
            } else if (!strcmp(prop, "pause")) {
                out = xmalloc(sizeof *out);
                out->type = EV_PAUSE;
                out->data.flag = json_object_get_boolean(data);
            }
        }
    } else if (!strcmp(which, "end-file")) {
        json_object *reason = NULL;
        if (json_object_object_get_ex(root, "reason", &reason) &&
            !strcmp(json_object_get_string(reason), "eof")) {
            out = xmalloc(sizeof *out);
            out->type = EV_EOF;
        }
    }
    if (out) queue_push(app, out);
    json_object_put(root);
}
static void *read_loop(void *arg) {
    struct { Mpv *mpv; App *app; } *args = arg;
    Mpv *mpv = args->mpv;
    App *app = args->app;
    free(args);
    char line[32768];
    size_t len = 0;
    while (atomic_load(&mpv->running)) {
        struct pollfd fd = { .fd = mpv->read_sock, .events = POLLIN };
        int ready = poll(&fd, 1, 150);
        if (ready <= 0) continue;
        if (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        if (!(fd.revents & POLLIN)) continue;
        char buffer[4096];
        ssize_t n = read(mpv->read_sock, buffer, sizeof buffer);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; ++i) {
            char c = buffer[i];
            if (c == '\n') {
                line[len] = '\0';
                reader_line(app, line);
                len = 0;
            } else if (len + 1 < sizeof line) line[len++] = c;
            else len = 0;
        }
    }
    return NULL;
}
static int connect_unix(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(fd); return -1; }
    return fd;
}
bool mpv_start(Mpv *mpv, App *app) {
    memset(mpv, 0, sizeof *mpv);
    mpv->sock = -1; mpv->read_sock = -1; mpv->pid = -1;
    pthread_mutex_init(&mpv->write_lock, NULL);
    char template[] = "/tmp/tmp-mpv-XXXXXX";
    socket_dir = xstrdup(template);
    if (!mkdtemp(socket_dir)) return false;
    char *path = path_join(socket_dir, "socket");
    pid_t pid = fork();
    if (pid < 0) { free(path); return false; }
    if (!pid) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, STDIN_FILENO); dup2(null, STDOUT_FILENO); dup2(null, STDERR_FILENO); close(null); }
        char *ipc = sformat("--input-ipc-server=%s", path);
        char *args[] = {"mpv", "--no-config", "--no-video", "--idle=yes", "--keep-open=no", "--force-window=no",
            "--terminal=no", "--no-osc", "--no-input-default-bindings", "--ytdl=no", "--volume-max=130",
            "--demuxer-max-bytes=16MiB", "--demuxer-max-back-bytes=4MiB", "--cache-secs=8",
            "--ao=pulse,", ipc, NULL};
        execvp("mpv", args);
        _exit(127);
    }
    mpv->pid = pid;
    for (int attempt = 0; attempt < 100; ++attempt) {
        mpv->sock = connect_unix(path);
        if (mpv->sock >= 0) break;
        if (waitpid(pid, NULL, WNOHANG) == pid) break;
        usleep(30000);
    }
    free(path);
    if (mpv->sock < 0) { kill(pid, SIGTERM); waitpid(pid, NULL, 0); mpv->pid = -1; return false; }
    mpv->read_sock = dup(mpv->sock);
    atomic_store(&mpv->running, true);
    struct { Mpv *mpv; App *app; } *args = xmalloc(sizeof *args);
    args->mpv = mpv; args->app = app;
    if (pthread_create(&mpv->thread, NULL, read_loop, args) != 0) {
        free(args); mpv_stop(mpv); return false;
    }
    const char *properties[] = {"time-pos", "duration", "pause", "volume"};
    for (int i = 0; i < 4; ++i) {
        char *json = sformat("{\"command\":[\"observe_property\",%d,\"%s\"]}", i + 1, properties[i]);
        send_command(mpv, json);
        free(json);
    }
    return true;
}
void mpv_play(Mpv *m, const char *url) {
    json_object *root = json_object_new_object();
    json_object *commands = json_object_new_array();
    json_object_array_add(commands, json_object_new_string("loadfile"));
    json_object_array_add(commands, json_object_new_string(url));
    json_object_array_add(commands, json_object_new_string("replace"));
    json_object_object_add(root, "command", commands);
    send_command(m, json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
    json_object_put(root);
    mpv_pause(m, false);
}
void mpv_pause(Mpv *m, bool paused) {
    send_command(m, paused ? "{\"command\":[\"set_property\",\"pause\",true]}" :
                            "{\"command\":[\"set_property\",\"pause\",false]}");
}
void mpv_seek(Mpv *m, int seconds) {
    char *cmd = sformat("{\"command\":[\"seek\",%d,\"relative\"]}", seconds);
    send_command(m, cmd); free(cmd);
}
void mpv_volume(Mpv *m, int volume) {
    char *cmd = sformat("{\"command\":[\"set_property\",\"volume\",%d]}", volume);
    send_command(m, cmd); free(cmd);
}
void mpv_stop(Mpv *m) {
    if (atomic_load(&m->running)) send_command(m, "{\"command\":[\"quit\"]}");
    atomic_store(&m->running, false);
    if (m->sock >= 0) shutdown(m->sock, SHUT_RDWR);
    if (m->read_sock >= 0) shutdown(m->read_sock, SHUT_RDWR);
    if (m->sock >= 0) close(m->sock);
    if (m->read_sock >= 0) close(m->read_sock);
    m->sock = -1; m->read_sock = -1;
    if (m->pid > 0) {
        kill(m->pid, SIGTERM);
        for (int n = 0; n < 20; ++n) {
            if (waitpid(m->pid, NULL, WNOHANG) == m->pid) break;
            usleep(20000);
        }
        kill(m->pid, SIGKILL);
        waitpid(m->pid, NULL, 0);
        m->pid = -1;
        if (m->thread) pthread_join(m->thread, NULL);
    }
    if (socket_dir) {
        char *path = path_join(socket_dir, "socket");
        unlink(path); free(path);
        rmdir(socket_dir); free(socket_dir); socket_dir = NULL;
    }
    pthread_mutex_destroy(&m->write_lock);
}
