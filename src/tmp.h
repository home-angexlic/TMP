#ifndef TMP_H
#define TMP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/types.h>
#include <time.h>

typedef struct {
    char *title, *artist, *album, *path, *id;
    int number, disc;
    double duration;
} Track;
typedef struct { Track *items; size_t len, cap; } Library;
typedef struct { double time; char *text; } LyricLine;
typedef struct {
    LyricLine *synced; size_t synced_len;
    char **plain; size_t plain_len;
} Lyrics;
typedef struct {
    unsigned char *rgb, *png;
    size_t png_len;
    int width, height;
} Artwork;
typedef struct { char *url, *user, *salt, *token; } Credentials;
typedef enum { SOURCE_LOCAL, SOURCE_NAV } Source;
typedef enum { SCREEN_SOURCE, SCREEN_LOGIN, SCREEN_LOADING, SCREEN_PLAYER, SCREEN_MENU, SCREEN_SETTINGS } Screen;
typedef enum { EV_LOCAL, EV_NAV, EV_EXTRAS, EV_POS, EV_DUR, EV_PAUSE, EV_VOL, EV_EOF, EV_ERROR } EventType;
typedef struct Event {
    EventType type;
    unsigned generation;
    union {
        double number;
        int flag;
        char *error;
        Library *library;
        struct { Artwork *art; Lyrics *lyrics; } extras;
    } data;
    struct Event *next;
} Event;

typedef struct {
    pid_t pid;
    int sock, read_sock;
    pthread_t thread;
    pthread_mutex_t write_lock;
    atomic_bool running;
} Mpv;
typedef struct {
    pid_t pid;
    int outfd;
    pthread_t thread;
    pthread_mutex_t mutex;
    atomic_bool running;
    unsigned char bars[64];
    size_t count;
    char *source, *config_path;
    char *output_sink;
    char sink_name[80], monitor_name[96];
    long module_id;
    unsigned last_stream;
    atomic_bool ready, failed, route_requested;
    bool installed;
} Cava;

typedef struct {
    char *music_directory;
    bool show_artwork, show_lyrics, show_visualizer;
    int scroll_delay_ms;
    int terminal_color;
} Config;

typedef struct {
    Config config;
    Screen screen, menu_return;
    int menu_selected, settings_selected;
    Source source, source_choice;
    Library library;
    size_t *visible, visible_len;
    size_t selected, list_top;
    unsigned view_generation;
    int current;
    int *history; size_t history_len, history_cap;
    int *remaining; size_t remain_len, remain_cap;
    int *forward; size_t forward_len, forward_cap;
    unsigned generation;
    double position, duration, lyric_offset;
    uint64_t position_updated_at;
    int volume;
    bool shuffle, paused, running;
    bool search_open, search_pending;
    char search[512], login_url[512], login_user[256], login_pass[256];
    int login_focus;
    uint64_t search_at, last_nav_at;
    char notice[256], loading[256];
    uint64_t notice_at;
    Credentials *creds;
    Artwork *art;
    Lyrics *lyrics;
    bool lyrics_ready;
    Mpv mpv;
    Cava cava;
    pthread_mutex_t events_lock;
    Event *events_head, *events_tail;
} App;

uint64_t clock_millis(void);
void *xmalloc(size_t size);
char *xstrdup(const char *str);
char *sformat(const char *format, ...);
char *home_path(const char *suffix);
char *music_path(const Config *config);
void config_load(Config *config);
void config_free(Config *config);
void config_save_defaults(const Config *config);
char *path_join(const char *a, const char *b);
char *read_text(const char *path, size_t limit);
int write_private(const char *path, const char *bytes);
int run_capture(char *const argv[], unsigned char **bytes, size_t *len, int timeout_ms, size_t max_bytes);
bool have_command(const char *name);
void free_track(Track *t);
void free_library(Library *l);
void library_add(Library *l, Track t);
void library_sort(Library *l);
char *time_string(double seconds);

Library *local_scan(const char *root);
Artwork *local_artwork(const char *path);
Lyrics *local_lyrics(const Track *track);
Credentials *credentials_new(const char *url, const char *user, const char *password);
Credentials *credentials_load(void);
void credentials_store(const Credentials *c);
void credentials_remove(void);
void credentials_free(Credentials *c);
Library *nav_load(const Credentials *c, char **error);
Artwork *nav_artwork(const Credentials *c, const char *id);
Lyrics *nav_lyrics(const Credentials *c, const char *id);
char *nav_stream_url(const Credentials *c, const char *id);
unsigned char *http_bytes(const char *url, size_t *len, size_t max_size);
Lyrics *lyrics_parse(const char *text);
void lyrics_sort(Lyrics *lyrics);
Lyrics *lyrics_lrclib(const Track *track);
void lyrics_free(Lyrics *l);
Artwork *art_decode(const unsigned char *bytes, size_t len);
void artwork_free(Artwork *art);
void art_draw(App *app, int x, int y, int w, int h, bool kitty);

bool mpv_start(Mpv *m, App *app);
void mpv_stop(Mpv *m);
void mpv_play(Mpv *m, const char *url);
void mpv_seek(Mpv *m, int seconds);
void mpv_volume(Mpv *m, int volume);
void mpv_pause(Mpv *m, bool paused);
bool cava_start(Cava *c);
void cava_stop(Cava *c);

void queue_push(App *app, Event *event);
Event *queue_take(App *app);
void app_init(App *app);
void app_shutdown(App *app);
void app_key(App *app, int code);
void app_mouse(App *app, int direction);
void app_tick(App *app);
void app_play(App *app, int idx, bool manual);
void app_next(App *app);
void app_prev(App *app);
void app_filter(App *app);
void app_notice(App *app, const char *text);
void state_load(App *app);
void state_save(App *app);
int ui_init(void);
void ui_close(void);
void ui_draw(App *app);
void ui_resized(void);

#endif
