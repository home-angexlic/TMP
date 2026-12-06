#include "tmp.h"
#include <curl/curl.h>
#include <json-c/json.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <unistd.h>

#define K_UP 1001
#define K_DOWN 1002
#define K_LEFT 1003
#define K_RIGHT 1004
#define K_ESC 1005
#define K_ENTER 1006
#define K_BACKSPACE 1007
#define K_TAB 1008

static void stack_push(int **stack, size_t *len, size_t *cap, int value) {
    if (*len == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        int *next = realloc(*stack, *cap * sizeof(int));
        if (!next) return;
        *stack = next;
    }
    (*stack)[(*len)++] = value;
}
static bool is_visible(const App *app, int index) {
    for (size_t i = 0; i < app->visible_len; ++i)
        if ((int)app->visible[i] == index) return true;
    return false;
}
static void shuffle_reset(App *app) {
    app->remain_len = 0;
    app->forward_len = 0;
    for (size_t i = 0; i < app->visible_len; ++i)
        if ((int)app->visible[i] != app->current)
            stack_push(&app->remaining, &app->remain_len, &app->remain_cap, (int)app->visible[i]);
    if (!app->remain_len && app->visible_len == 1)
        stack_push(&app->remaining, &app->remain_len, &app->remain_cap, (int)app->visible[0]);
    for (size_t i = app->remain_len; i > 1; --i) {
        size_t j = (size_t)random() % i;
        int tmp = app->remaining[j]; app->remaining[j] = app->remaining[i - 1]; app->remaining[i - 1] = tmp;
    }
}
static void shuffle_refill(App *app) {
    size_t old_forward = app->forward_len;
    int *forward = xmalloc((old_forward ? old_forward : 1) * sizeof(int));
    memcpy(forward, app->forward, old_forward * sizeof(int));
    shuffle_reset(app);
    for (size_t i = 0; i < old_forward; i++) stack_push(&app->forward, &app->forward_len, &app->forward_cap, forward[i]);
    free(forward);
}
static void bag_remove(App *app, int track) {
    for (size_t i = 0; i < app->remain_len; ++i) {
        if (app->remaining[i] == track) {
            app->remaining[i] = app->remaining[--app->remain_len];
            return;
        }
    }
}
void queue_push(App *app, Event *event) {
    if (!event) return;
    event->next = NULL;
    pthread_mutex_lock(&app->events_lock);
    if (app->events_tail) app->events_tail->next = event;
    else app->events_head = event;
    app->events_tail = event;
    pthread_mutex_unlock(&app->events_lock);
}
Event *queue_take(App *app) {
    pthread_mutex_lock(&app->events_lock);
    Event *event = app->events_head;
    if (event) {
        app->events_head = event->next;
        if (!app->events_head) app->events_tail = NULL;
    }
    pthread_mutex_unlock(&app->events_lock);
    return event;
}
void app_notice(App *app, const char *text) {
    snprintf(app->notice, sizeof app->notice, "%s", text ? text : "");
    app->notice_at = clock_millis();
}
void state_load(App *app) {
    app->volume = 100;
    app->source = SOURCE_LOCAL;
    char *file = home_path(".tmp-state.json");
    char *text = read_text(file, 8192);
    free(file);
    if (!text) return;
    json_object *obj = json_tokener_parse(text); free(text);
    if (!obj) return;
    json_object *v = NULL;
    if (json_object_object_get_ex(obj, "volume", &v)) app->volume = json_object_get_int(v);
    if (app->volume < 0) app->volume = 0;
    if (app->volume > 130) app->volume = 130;
    if (json_object_object_get_ex(obj, "shuffle", &v)) app->shuffle = json_object_get_boolean(v);
    if (json_object_object_get_ex(obj, "source", &v))
        app->source = !strcmp(json_object_get_string(v), "navidrome") ? SOURCE_NAV : SOURCE_LOCAL;
    json_object_put(obj);
}
void state_save(App *app) {
    json_object *root = json_object_new_object();
    json_object_object_add(root, "volume", json_object_new_int(app->volume));
    json_object_object_add(root, "shuffle", json_object_new_boolean(app->shuffle));
    json_object_object_add(root, "source", json_object_new_string(app->source == SOURCE_NAV ? "navidrome" : "local"));
    char *path = home_path(".tmp-state.json");
    (void)write_private(path, json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
    free(path); json_object_put(root);
}
typedef struct { App *app; bool nav; Credentials *creds; char *path; } LoadTask;
static Credentials *creds_copy(const Credentials *c) {
    if (!c) return NULL;
    Credentials *out = xmalloc(sizeof *out);
    *out = (Credentials){ xstrdup(c->url), xstrdup(c->user), xstrdup(c->salt), xstrdup(c->token) };
    return out;
}
static void *load_worker(void *arg) {
    LoadTask *task = arg;
    char *error = NULL;
    Library *tracks = task->nav ? nav_load(task->creds, &error) : local_scan(task->path);
    Event *event = xmalloc(sizeof *event);
    event->type = task->nav ? EV_NAV : EV_LOCAL;
    event->data.library = tracks;
    queue_push(task->app, event);
    if (!tracks && error) {
        Event *message = xmalloc(sizeof *message);
        message->type = EV_ERROR;
        message->data.error = error;
        queue_push(task->app, message);
    } else free(error);
    credentials_free(task->creds);
    free(task->path); free(task);
    return NULL;
}
static void start_loading(App *app, bool nav, Credentials *creds) {
    LoadTask *task = xmalloc(sizeof *task);
    task->app = app; task->nav = nav; task->creds = creds_copy(creds);
    task->path = nav ? NULL : music_path(&app->config);
    snprintf(app->loading, sizeof app->loading, "%s", nav ? "Connecting to Navidrome ..." : "Scanning your music library ...");
    app->screen = SCREEN_LOADING;
    pthread_t tid;
    if (pthread_create(&tid, NULL, load_worker, task) == 0) pthread_detach(tid);
    else { credentials_free(task->creds); free(task->path); free(task); app->screen = SCREEN_SOURCE; app_notice(app, "Could not start library scan"); }
}
static void choose_source(App *app) {
    app->source = app->source_choice;
    state_save(app);
    if (app->source == SOURCE_LOCAL) start_loading(app, false, NULL);
    else {
        credentials_free(app->creds);
        app->creds = credentials_load();
        if (app->creds) start_loading(app, true, app->creds);
        else { app->screen = SCREEN_LOGIN; app->login_focus = 0; }
    }
}
static void finish_login(App *app) {
    if (!app->login_url[0] || !app->login_user[0] || !app->login_pass[0]) {
        app_notice(app, "Enter server URL, username and password"); return;
    }
    credentials_free(app->creds);
    app->creds = credentials_new(app->login_url, app->login_user, app->login_pass);
    memset(app->login_pass, 0, sizeof app->login_pass);
    if (!app->creds) { app_notice(app, "Could not generate secure Subsonic token"); return; }
    start_loading(app, true, app->creds);
}
typedef struct { App *app; unsigned generation; Track track; Credentials *creds; bool want_artwork, want_lyrics; } ExtrasTask;
static void *extras_worker(void *arg) {
    ExtrasTask *task = arg;
    Track *t = &task->track;
    Artwork *art = task->want_artwork
        ? (t->path ? local_artwork(t->path) : nav_artwork(task->creds, t->id)) : NULL;
    Lyrics *lyrics = task->want_lyrics
        ? (t->path ? local_lyrics(t) : nav_lyrics(task->creds, t->id)) : NULL;
    if (task->want_lyrics && (!lyrics || !lyrics->synced_len)) {
        Lyrics *online = lyrics_lrclib(t);
        if (online && online->synced_len) {
            lyrics_free(lyrics);
            lyrics = online;
        } else if (!lyrics) lyrics = online;
        else lyrics_free(online);
    }
    Event *event = xmalloc(sizeof *event);
    event->type = EV_EXTRAS;
    event->generation = task->generation;
    event->data.extras.art = art;
    event->data.extras.lyrics = lyrics;
    queue_push(task->app, event);
    credentials_free(task->creds);
    free_track(t);
    free(task);
    return NULL;
}
static void request_extras(App *app, Track *track) {
    ExtrasTask *task = xmalloc(sizeof *task);
    task->app = app;
    task->want_artwork = app->config.show_artwork;
    task->want_lyrics = app->config.show_lyrics;
    task->generation = app->generation;
    task->track = (Track){ .title = xstrdup(track->title), .artist = xstrdup(track->artist),
        .album = xstrdup(track->album), .path = track->path ? xstrdup(track->path) : NULL,
        .id = track->id ? xstrdup(track->id) : NULL, .duration = track->duration };
    task->creds = creds_copy(app->creds);
    pthread_t tid;
    if (pthread_create(&tid, NULL, extras_worker, task) == 0) pthread_detach(tid);
    else { credentials_free(task->creds); free_track(&task->track); free(task); app_notice(app, "Could not load artwork and lyrics"); }
}
void app_play(App *app, int idx, bool manual) {
    if (idx < 0 || (size_t)idx >= app->library.len || app->mpv.pid < 0) return;
    Track *track = &app->library.items[idx];
    char *url = track->path ? xstrdup(track->path) : nav_stream_url(app->creds, track->id);
    if (!url) { app_notice(app, "Cannot build stream URL"); return; }
    if (manual) {
        if (app->current >= 0 && app->current != idx)
            stack_push(&app->history, &app->history_len, &app->history_cap, app->current);
        app->forward_len = 0;
        if (app->shuffle) bag_remove(app, idx);
    }
    mpv_play(&app->mpv, url);
    free(url);
    app->current = idx;
    app->position = 0;
    app->duration = track->duration;
    app->lyric_offset = 0;
    app->position_updated_at = 0;
    app->paused = false;
    app->generation++;
    artwork_free(app->art); app->art = NULL;
    lyrics_free(app->lyrics); app->lyrics = NULL;
    app->lyrics_ready = false;
    for (size_t i = 0; i < app->visible_len; i++)
        if ((int)app->visible[i] == idx) { app->selected = i; break; }
    request_extras(app, track);
}
void app_next(App *app) {
    if (!app->visible_len) return;
    int idx = -1;
    if (app->shuffle) {
        while (app->forward_len) {
            int candidate = app->forward[--app->forward_len];
            if (is_visible(app, candidate)) { idx = candidate; bag_remove(app, idx); break; }
        }
        if (idx < 0) {
            if (!app->remain_len) shuffle_refill(app);
            if (app->remain_len) idx = app->remaining[--app->remain_len];
        }
    } else {
        size_t current_index = app->visible_len - 1;
        for (size_t i = 0; i < app->visible_len; i++)
            if ((int)app->visible[i] == app->current) { current_index = i; break; }
        idx = (int)app->visible[(current_index + 1) % app->visible_len];
    }
    if (idx < 0) return;
    if (app->current >= 0 && app->current != idx)
        stack_push(&app->history, &app->history_len, &app->history_cap, app->current);
    app_play(app, idx, false);
}
void app_prev(App *app) {
    if (app->current < 0) return;
    if (app->position > 3.0) { app_play(app, app->current, false); return; }
    while (app->history_len) {
        int idx = app->history[--app->history_len];
        if (!is_visible(app, idx)) continue;
        if (app->shuffle && app->current != idx)
            stack_push(&app->forward, &app->forward_len, &app->forward_cap, app->current);
        app_play(app, idx, false);
        return;
    }
    if (app->shuffle) { app_play(app, app->current, false); return; }
    for (size_t i = 0; i < app->visible_len; ++i) {
        if ((int)app->visible[i] == app->current) {
            app_play(app, (int)app->visible[(i + app->visible_len - 1) % app->visible_len], false);
            return;
        }
    }
}
void app_filter(App *app) {
    free(app->visible);
    app->visible = xmalloc((app->library.len ? app->library.len : 1) * sizeof(size_t));
    app->visible_len = 0;
    char *text = xstrdup(app->search);
    char *words[64] = {0}; size_t nwords = 0;
    char *save = NULL;
    for (char *word = strtok_r(text, " \t", &save); word && nwords < 64; word = strtok_r(NULL, " \t", &save))
        words[nwords++] = word;
    for (size_t i = 0; i < app->library.len; ++i) {
        Track *t = &app->library.items[i];
        bool pass = true;
        for (size_t j = 0; j < nwords; ++j)
            if (!strcasestr(t->title, words[j]) &&
                !strcasestr(t->artist, words[j]) &&
                !strcasestr(t->album, words[j])) { pass = false; break; }
        if (pass) app->visible[app->visible_len++] = i;
    }
    free(text);
    app->selected = app->list_top = 0;
    shuffle_reset(app);
    app->search_pending = false;
    app->view_generation++;
}
void app_init(App *app) {
    memset(app, 0, sizeof *app);
    app->running = true;
    app->current = -1;
    app->screen = SCREEN_SOURCE;
    pthread_mutex_init(&app->events_lock, NULL);
    srandom((unsigned)(clock_millis() ^ getpid()));
    curl_global_init(CURL_GLOBAL_DEFAULT);
    config_load(&app->config);
    state_load(app);
    app->source_choice = app->source;
    if (!mpv_start(&app->mpv, app)) app_notice(app, "mpv missing — install mpv to enable playback");
    if (app->mpv.pid > 0) {
        char pid[32]; snprintf(pid, sizeof pid, "%ld", (long)app->mpv.pid);
        setenv("TMP_MPV_PID", pid, 1);
        mpv_volume(&app->mpv, app->volume);
    }
    if (app->config.show_visualizer) cava_start(&app->cava);
}
void app_shutdown(App *app) {
    app->running = false;
    state_save(app);
    if (app->config.show_visualizer) cava_stop(&app->cava);
    config_free(&app->config);
    mpv_stop(&app->mpv);
}
static void loaded(App *app, Library *lib) {
    if (!lib) {
        if (app->source == SOURCE_NAV) {
            credentials_remove(); credentials_free(app->creds); app->creds = NULL;
            app->screen = SCREEN_LOGIN;
            app_notice(app, "Saved login failed. Enter credentials again.");
        } else {
            app->screen = SCREEN_SOURCE;
            app_notice(app, "Music folder not found; set TMP_MUSIC=/path");
        }
        return;
    }
    if (app->source == SOURCE_NAV && app->creds) credentials_store(app->creds);
    for (size_t i = 0; i < app->library.len; i++) free_track(&app->library.items[i]);
    free(app->library.items);
    app->library = *lib; free(lib);
    app->current = -1; app->position = app->duration = 0;
    app->history_len = 0;
    app->search[0] = 0; app->search_open = false;
    app_filter(app);
    app->screen = SCREEN_PLAYER;
    if (!app->library.len) app_notice(app, "No songs found");
}
void app_tick(App *app) {
    for (Event *ev; (ev = queue_take(app)); ) {
        switch (ev->type) {
        case EV_LOCAL: case EV_NAV: loaded(app, ev->data.library); break;
        case EV_EXTRAS:
            if (ev->generation == app->generation) {
                artwork_free(app->art); lyrics_free(app->lyrics);
                app->art = ev->data.extras.art;
                app->lyrics = ev->data.extras.lyrics;
                app->lyrics_ready = true;
            } else {
                artwork_free(ev->data.extras.art);
                lyrics_free(ev->data.extras.lyrics);
            }
            break;
        case EV_POS: if (ev->data.number >= 0) { app->position = ev->data.number; app->position_updated_at = clock_millis(); } break;
        case EV_DUR: if (ev->data.number > 0) app->duration = ev->data.number; break;
        case EV_PAUSE: app->paused = ev->data.flag != 0; break;
        case EV_VOL: {
            int volume = (int)round(ev->data.number);
            if (volume >= 0 && volume <= 130 && volume != app->volume) {
                app->volume = volume; state_save(app);
            }
            break;
        }
        case EV_EOF: if (app->current >= 0) app_next(app); break;
        case EV_ERROR: app_notice(app, ev->data.error); free(ev->data.error); break;
        }
        free(ev);
    }
    if (app->search_pending && clock_millis() >= app->search_at + 150) app_filter(app);
    if (app->notice[0] && clock_millis() - app->notice_at > 4000) app->notice[0] = 0;
}
static void move_selection(App *app, int delta) {
    if (!app->visible_len) return;
    if (clock_millis() - app->last_nav_at < (uint64_t)app->config.scroll_delay_ms) return;
    app->last_nav_at = clock_millis();
    int64_t next = (int64_t)app->selected + delta;
    if (next < 0) next = (int64_t)app->visible_len - 1;
    if (next >= (int64_t)app->visible_len) next = 0;
    app->selected = (size_t)next;
}
void app_mouse(App *app, int direction) {
    if (app->screen == SCREEN_PLAYER && !app->search_open) move_selection(app, direction);
}
static void menu_open(App *app) {
    app->menu_return = app->screen;
    app->menu_selected = 0;
    app->screen = SCREEN_MENU;
}
static void refresh_extras(App *app) {
    if (app->current < 0 || (size_t)app->current >= app->library.len) return;
    app->generation++;
    artwork_free(app->art); app->art = NULL;
    lyrics_free(app->lyrics); app->lyrics = NULL;
    app->lyrics_ready = false;
    request_extras(app, &app->library.items[app->current]);
}
static void settings_change(App *app, int direction) {
    Config *config = &app->config;
    switch (app->settings_selected) {
    case 0:
        config->color_scheme = (config->color_scheme + 7 + (direction > 0 ? 1 : -1)) % 7;
        break;
    case 1:
        app->color_input[0] = '#';
        app->color_input[1] = 0;
        app->screen = SCREEN_COLOR_INPUT;
        return;
    case 2:
        config->show_artwork = !config->show_artwork;
        refresh_extras(app);
        break;
    case 3:
        config->show_lyrics = !config->show_lyrics;
        refresh_extras(app);
        break;
    case 4:
        config->show_visualizer = !config->show_visualizer;
        if (config->show_visualizer) cava_start(&app->cava);
        else cava_stop(&app->cava);
        break;
    case 5: {
        int delay = config->scroll_delay_ms + (direction > 0 ? 25 : -25);
        if (delay < 0) delay = 0;
        if (delay > 400) delay = 400;
        config->scroll_delay_ms = delay;
        break;
    }
    case 6:
        app->screen = SCREEN_MENU;
        return;
    default: return;
    }
    config_save_defaults(config);
}
static void type_field(char *field, size_t cap, int key) {
    size_t len = strlen(field);
    if (key == K_BACKSPACE || key == 127) {
        if (len) {
            do { --len; } while (len && ((unsigned char)field[len] & 0xC0) == 0x80);
            field[len] = '\0';
        }
    } else if (key >= 32 && key <= 255 && len + 1 < cap) {
        field[len] = (char)key; field[len + 1] = 0;
    }
}
void app_key(App *app, int key) {
    if (key == 3) { app->running = false; return; }
    if (app->screen == SCREEN_MENU) {
        if (key == K_ESC) { app->screen = app->menu_return; return; }
        if (key == K_UP) app->menu_selected = (app->menu_selected + 2) % 3;
        else if (key == K_DOWN || key == K_TAB) app->menu_selected = (app->menu_selected + 1) % 3;
        else if (key == K_ENTER) {
            if (app->menu_selected == 0) app->screen = app->menu_return;
            else if (app->menu_selected == 1) { app->settings_selected = 0; app->screen = SCREEN_SETTINGS; }
            else app->running = false;
        }
        return;
    }
    if (app->screen == SCREEN_SETTINGS) {
        if (key == K_ESC) { app->screen = SCREEN_MENU; return; }
        if (key == K_UP) app->settings_selected = (app->settings_selected + 6) % 7;
        else if (key == K_DOWN || key == K_TAB) app->settings_selected = (app->settings_selected + 1) % 7;
        else if (key == K_LEFT) settings_change(app, -1);
        else if (key == K_RIGHT || key == K_ENTER) settings_change(app, 1);
        return;
    }
    if (app->screen == SCREEN_COLOR_INPUT) {
        if (key == K_ESC) { app->screen = SCREEN_SETTINGS; return; }
        if (key == K_ENTER) {
            if (!config_valid_accent(app->color_input)) {
                app_notice(app, "Enter 6 hex digits, e.g. FCC440");
                return;
            }
            snprintf(app->config.custom_accent, sizeof app->config.custom_accent, "%s", app->color_input);
            app->config.color_scheme = 6;
            config_save_defaults(&app->config);
            app->screen = SCREEN_SETTINGS;
            app->notice[0] = 0;
            return;
        }
        size_t used = strlen(app->color_input);
        if ((key == K_BACKSPACE || key == 127) && used > 1) app->color_input[used - 1] = 0;
        else if (key < 128 && isxdigit((unsigned char)key) && used < 7) {
            app->color_input[used] = (char)key;
            app->color_input[used + 1] = 0;
        }
        return;
    }
    if (app->screen == SCREEN_SOURCE) {
        if (key == K_UP || key == K_DOWN || key == K_TAB) app->source_choice = app->source_choice == SOURCE_LOCAL ? SOURCE_NAV : SOURCE_LOCAL;
        else if (key == K_ENTER) choose_source(app);
        else if (key == K_ESC) menu_open(app);
        else if (key == 'q') app->running = false;
        return;
    }
    if (app->screen == SCREEN_LOADING) { if (key == 'q') app->running = false; return; }
    if (app->screen == SCREEN_LOGIN) {
        if (key == K_ESC) { app->screen = SCREEN_SOURCE; app->notice[0] = 0; return; }
        if (key == K_TAB || key == K_DOWN) { app->login_focus = (app->login_focus + 1) % 3; return; }
        if (key == K_UP) { app->login_focus = (app->login_focus + 2) % 3; return; }
        if (key == K_ENTER) { if (app->login_focus == 2) finish_login(app); else app->login_focus++; return; }
        switch (app->login_focus) {
            case 0: type_field(app->login_url, sizeof app->login_url, key); break;
            case 1: type_field(app->login_user, sizeof app->login_user, key); break;
            case 2: type_field(app->login_pass, sizeof app->login_pass, key); break;
        }
        return;
    }
    if (app->search_open) {
        if (key == K_ESC) { app->search_open = false; app->search[0] = 0; app_filter(app); }
        else if (key == K_ENTER) { app->search_open = false; app_filter(app); }
        else {
            type_field(app->search, sizeof app->search, key);
            app->search_pending = true;
            app->search_at = clock_millis();
        }
        return;
    }
    switch (key) {
    case K_ESC: menu_open(app); break;
    case K_UP: move_selection(app, -1); break;
    case K_DOWN: move_selection(app, 1); break;
    case K_ENTER:
        if (app->selected < app->visible_len) app_play(app, (int)app->visible[app->selected], true);
        break;
    case K_LEFT: if (app->current >= 0) { mpv_seek(&app->mpv, -5); app->position = fmax(0, app->position - 5); } break;
    case K_RIGHT: if (app->current >= 0) { mpv_seek(&app->mpv, 5); app->position = fmin(app->duration, app->position + 5); } break;
    case '<': case ',': app->volume -= 5; if (app->volume < 0) app->volume = 0; mpv_volume(&app->mpv, app->volume); state_save(app); break;
    case '>': case '.': app->volume += 5; if (app->volume > 130) app->volume = 130; mpv_volume(&app->mpv, app->volume); state_save(app); break;
    case 'x':
        app->shuffle = !app->shuffle;
        shuffle_reset(app); state_save(app);
        if (app->shuffle && app->current < 0) app_next(app);
        break;
    case ' ': if (app->current >= 0) { app->paused = !app->paused; mpv_pause(&app->mpv, app->paused); } break;
    case 'n': app_next(app); break;
    case 'p': app_prev(app); break;
    case '/': app->search_open = true; break;
    case '[':
    case ']':
        if (app->current >= 0 && app->lyrics && app->lyrics->synced_len) {
            double change = key == '[' ? 0.25 : -0.25;
            app->lyric_offset = fmax(-10.0, fmin(10.0, app->lyric_offset + change));
            app_notice(app, key == '[' ? "Lyrics earlier by 0.25s" : "Lyrics later by 0.25s");
        }
        break;
    case '\\':
        if (app->current >= 0) {
            app->lyric_offset = 0;
            app_notice(app, "Lyrics timing reset");
        }
        break;
    case 'q': app->running = false; break;
    }
}
