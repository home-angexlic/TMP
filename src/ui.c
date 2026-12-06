#include "tmp.h"
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#define RESET "\033[0m"
#define GREEN theme_colors.accent
#define BRIGHT_GREEN theme_colors.accent
#define BLUE theme_colors.bold
#define ACCENT_BOLD theme_colors.bold
#define DARK "\033[2;39m"
#define DIM "\033[2;39m"
#define BOLD "\033[1m"
#define PLAYING theme_colors.bold
#define WARNING "\033[31m"

static struct {
    char accent[24], bold[28];
    int color;
} theme_colors = {.color = -1};
static void theme_update(const Config *config) {
    if (theme_colors.color == config->terminal_color) return;
    if (config->terminal_color == 16) {
        snprintf(theme_colors.accent, sizeof theme_colors.accent, "\033[39m");
        snprintf(theme_colors.bold, sizeof theme_colors.bold, "\033[1;39m");
    } else {
        snprintf(theme_colors.accent, sizeof theme_colors.accent,
                 "\033[38;5;%dm", config->terminal_color);
        snprintf(theme_colors.bold, sizeof theme_colors.bold,
                 "\033[1;38;5;%dm", config->terminal_color);
    }
    theme_colors.color = config->terminal_color;
}
static struct termios original;
static bool terminal_active = false;
static int screen_cols, screen_rows;
static Screen screen_last = SCREEN_SOURCE;
static unsigned art_generation_last = UINT32_MAX;
static Artwork *art_last = NULL;
static int size_last_w, size_last_h;
static bool kitty_last = false;
static int art_x, art_y, art_w, art_h;

static struct {
    bool valid;
    size_t selected, list_top, visible_len;
    unsigned view_generation;
    const size_t *visible;
    const Track *tracks;
    bool search_open, lyrics_ready;
    char search[512], notice[256];
    const Lyrics *lyrics;
    int lyric_frame, current, volume;
    unsigned generation;
    bool paused, shuffle, cava_installed, cava_ready, cava_failed;
    int64_t elapsed_second;
    double duration;
    unsigned char bars[64];
    size_t bar_count;
    uint64_t cava_draw_at;
} cache;


static void cursor(int x, int y) { printf("\033[%d;%dH", y + 1, x + 1); }
static void erase(int x, int y, int count) {
    if (count < 1) return;
    cursor(x, y); printf("\033[%dX", count);
}
static int cell_width(const char *text) {
    if (!text) return 0;
    mbstate_t state = {0};
    int cells = 0;
    const char *p = text;
    while (*p) {
        wchar_t c;
        size_t used = mbrtowc(&c, p, MB_CUR_MAX, &state);
        if (used == (size_t)-1 || used == (size_t)-2 || used == 0) { used = 1; memset(&state, 0, sizeof state); cells++; }
        else { int w = wcwidth(c); if (w > 0) cells += w; }
        p += used;
    }
    return cells;
}
static char *clip(const char *text, int max) {
    if (max <= 0) return xstrdup("");
    if (!text) return xstrdup("");
    if (cell_width(text) <= max) return xstrdup(text);
    mbstate_t state = {0};
    const char *p = text; int used_cells = 0;
    while (*p) {
        wchar_t c;
        size_t n = mbrtowc(&c, p, MB_CUR_MAX, &state);
        int w = 1;
        if (n == (size_t)-1 || n == (size_t)-2 || n == 0) { n = 1; memset(&state, 0, sizeof state); }
        else { w = wcwidth(c); if (w < 0) w = 0; }
        if (used_cells + w > max - 1) break;
        used_cells += w; p += n;
    }
    return sformat("%.*s…", (int)(p - text), text);
}
static void paint(const char *text, const char *style, int limit) {
    char *cut = clip(text, limit);
    printf("%s%s" RESET, style, cut);
    free(cut);
}
static void line_center(int x, int y, int w, const char *text, const char *style) {
    char *cut = clip(text, w);
    int cells = cell_width(cut);
    cursor(x + (w - cells) / 2, y);
    printf("%s%s" RESET, style, cut);
    free(cut);
}
static void clear_full(void) {
    fputs(RESET "\033[2J\033[H", stdout);
    fputs("\033_Ga=d,d=A,q=2;\033\\", stdout);
    art_generation_last = UINT32_MAX; art_last = NULL; cache.valid = false;
}
int ui_init(void) {
    setlocale(LC_ALL, "");
    (void)setvbuf(stdout, NULL, _IOFBF, 64 * 1024);
    if (tcgetattr(STDIN_FILENO, &original) < 0) return -1;
    struct termios raw = original;
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    raw.c_oflag &= (tcflag_t)~OPOST;
    raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0) return -1;
    fputs("\033[?1049h\033[?25l\033[?1000h\033[?1006h", stdout);
    clear_full(); fflush(stdout);
    terminal_active = true;
    return 0;
}
void ui_close(void) {
    if (!terminal_active) return;
    fputs("\033_Ga=d,d=A,q=2;\033\\", stdout);
    fputs("\033[0m\033[?1006l\033[?1000l\033[?25h\033[?1049l", stdout);
    fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &original);
    terminal_active = false;
}
void ui_resized(void) { size_last_w = size_last_h = -1; cache.valid = false; }
static void draw_source(App *app) {
    int w = screen_cols < 44 ? screen_cols : 44;
    int x = (screen_cols - w) / 2;
    int y = screen_rows / 2 - 3;
    if (y < 0) y = 0;
    line_center(x, y, w, "tmp - where's your music?", ACCENT_BOLD);
    for (int i = 0; i < 2; ++i) {
        const char *name = i == 0 ? "Local files" : "Navidrome";
        char *option = sformat("%s %s", (int)app->source_choice == i ? "›" : " ", name);
        line_center(x, y + 2 + i, w, option, (int)app->source_choice == i ? ACCENT_BOLD : RESET);
        free(option);
    }
    line_center(x, y + 6, w, "↑↓ select   enter open   q quit", DARK);
    if (app->notice[0]) line_center(x, y + 7, w, app->notice, WARNING);
}
static void draw_login(App *app) {
    int w = screen_cols < 58 ? screen_cols : 58;
    int x = (screen_cols - w) / 2, y = screen_rows / 2 - 6;
    if (y < 0) y = 0;
    line_center(x, y, w, "Navidrome login", ACCENT_BOLD);
    const char *labels[3] = {"URL", "Username", "Password"};
    const char *placeholders[3] = {"https://music.example.com", "username", "password"};
    const char *values[3] = {app->login_url, app->login_user, app->login_pass};
    for (int i = 0; i < 3; i++) {
        char *value = NULL;
        if (!values[i][0]) value = xstrdup(placeholders[i]);
        else if (i == 2) { value = xmalloc(strlen(values[i]) * 3 + 1); for (size_t j = 0; j < strlen(values[i]); j++) strcat(value, "•"); }
        else value = xstrdup(values[i]);
        char *row = sformat("%s %-9s  %s", app->login_focus == i ? "›" : " ", labels[i], value);
        erase(x, y + 2 + i * 2, w);
        cursor(x, y + 2 + i * 2);
        paint(row, app->login_focus == i ? ACCENT_BOLD : RESET, w);
        free(row); free(value);
    }
    line_center(x, y + 9, w, "tab next   enter connect   esc back", DARK);
    if (app->notice[0]) line_center(x, y + 10, w, app->notice, WARNING);
}
static void draw_loading(App *app) {
    int w = screen_cols < 60 ? screen_cols : 60;
    int x = (screen_cols - w) / 2, y = screen_rows / 2;
    line_center(x, y - 1, w, "tmp", ACCENT_BOLD);
    line_center(x, y + 1, w, app->loading, DIM);
}
static void pad_field(const char *text, int max, const char *style) {
    if (max <= 0) return;
    char *cut = clip(text, max);
    int used = cell_width(cut);
    printf("%s%s" RESET, style, cut);
    for (int i = used; i < max; i++) putchar(' ');
    free(cut);
}
static bool artist_first(const App *app, size_t i) {
    if (!i) return true;
    const Track *curr = &app->library.items[app->visible[i]];
    const Track *prev = &app->library.items[app->visible[i - 1]];
    return strcasecmp(curr->artist, prev->artist) != 0;
}
static size_t *display_rows;
static size_t display_len;
static const size_t *display_visible;
static size_t display_visible_len;
static unsigned display_generation = UINT32_MAX;
static void display_prepare(const App *app) {
    if (display_generation == app->view_generation &&
        display_visible == app->visible && display_visible_len == app->visible_len) return;
    free(display_rows);
    display_rows = NULL;
    display_len = 0;
    display_visible = app->visible;
    display_visible_len = app->visible_len;
    display_generation = app->view_generation;
    if (!app->visible_len || app->visible_len > SIZE_MAX / (2 * sizeof(size_t))) return;
    display_rows = xmalloc(app->visible_len * 2 * sizeof(size_t));
    for (size_t i = 0; i < app->visible_len; ++i) {
        if (artist_first(app, i)) display_rows[display_len++] = i * 2;
        display_rows[display_len++] = i * 2 + 1;
    }
}
static size_t display_track_row(size_t index) {
    size_t lo = 0, hi = display_len;
    size_t target = index * 2 + 1;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (display_rows[mid] < target) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
static void draw_list(App *app, int x, int y, int w, int h) {
    int first_y = y;
    if (app->search_open && h > 1) {
        erase(x, first_y, w);
        cursor(x + 2, first_y);
        printf("/ %s▏", app->search);
        y++; h--;
    } else erase(x, first_y, w);
    if (h <= 0 || w < 10) return;
    display_prepare(app);
    size_t selected_row = display_track_row(app->selected);
    size_t total_rows = display_len;
    if (selected_row < app->list_top) app->list_top = selected_row;
    if (selected_row >= app->list_top + (size_t)h)
        app->list_top = selected_row - (size_t)h + 1;
    if (app->list_top + (size_t)h > total_rows)
        app->list_top = total_rows > (size_t)h ? total_rows - (size_t)h : 0;
    int list_x = x + 4;
    int total = w - 4;
    int tm = 5;
    int title = total * 62 / 100;
    int album = total - title - tm - 2;
    if (album < 1) album = 1;
    for (int row = 0; row < h; ++row) {
        int line_y = y + row;
        erase(x, line_y, w);
        cursor(x, line_y);
        if (total_rows > (size_t)h) {
            size_t scroll = app->list_top;
            size_t total_scroll = total_rows - (size_t)h;
            int thumb_size = (int)(((long long)h * h) / (total_rows ? total_rows : 1));
            if (thumb_size < 1) thumb_size = 1;
            if (thumb_size > h) thumb_size = h;
            int begin = total_scroll ? (int)((long long)scroll * (h - thumb_size) / total_scroll) : 0;
            printf("%s%s" RESET, row >= begin && row < begin + thumb_size ? GREEN : DARK,
                   row >= begin && row < begin + thumb_size ? "┃" : "│");
        }
        size_t visual_row = app->list_top + (size_t)row;
        if (visual_row >= display_len) continue;
        size_t code = display_rows[visual_row];
        size_t index = code >> 1;
        size_t track_index = app->visible[index];
        const Track *t = &app->library.items[track_index];
        if (!(code & 1)) {
            cursor(list_x - 2, line_y);
            paint(t->artist, ACCENT_BOLD, w - 4);
            continue;
        }
        bool selected = index == app->selected;
        bool playing = (int)track_index == app->current;
        cursor(x + 1, line_y);
        if (playing) { fputs(PLAYING, stdout); fputs("▶" RESET, stdout); }
        else fputs(" ", stdout);
        if (selected) { fputs(BLUE, stdout); fputs("›" RESET, stdout); }
        else fputs(" ", stdout);
        cursor(list_x, line_y);
        pad_field(t->title, title, playing ? PLAYING : selected ? BLUE : RESET);
        putchar(' ');
        pad_field(t->album, album, selected ? BLUE : DIM);
        putchar(' ');
        char *time = time_string(t->duration);
        pad_field(time, tm, selected ? BLUE : DARK);
        free(time);
        fputs(RESET, stdout);
    }
    if (!app->visible_len) {
        cursor(list_x, y);
        paint(app->library.len ? "No matching songs" : "No songs found", DARK, total);
    }
}
static double lyric_time(const App *app) {
    double pos = app->position;
    if (!app->paused && app->position_updated_at && app->current >= 0) {
        uint64_t now = clock_millis();
        uint64_t elapsed = now >= app->position_updated_at ? now - app->position_updated_at : 0;
        if (elapsed < 1000) pos += (double)elapsed / 1000.0;
    }
    pos += app->lyric_offset;
    return pos > 0 ? pos : 0;
}
static void draw_lyrics(App *app, int x, int y, int w, int h) {
    if (!app->config.show_lyrics) return;
    if (h <= 0 || w <= 0) return;
    for (int row = 0; row < h; row++) erase(x, y + row, w);
    if (app->current < 0) return;
    if (!app->lyrics_ready) { line_center(x, y, w, "...", DARK); return; }
    Lyrics *lyrics = app->lyrics;
    if (!lyrics) { line_center(x, y, w, "no lyrics found", DARK); return; }
    if (lyrics->synced_len) {
        int active = -1;
        size_t low = 0, high = lyrics->synced_len;
        while (low < high) {
            size_t mid = low + (high - low) / 2;
            if (lyrics->synced[mid].time <= lyric_time(app)) low = mid + 1;
            else high = mid;
        }
        if (low) active = (int)low - 1;
        int start = active - h / 2;
        if (start < 0) start = 0;
        if (start + h > (int)lyrics->synced_len && lyrics->synced_len >= (size_t)h)
            start = (int)lyrics->synced_len - h;
        for (int row = 0; row < h; row++) {
            int index = start + row;
            if (index >= (int)lyrics->synced_len) break;
            int distance = abs(index - active);
            const char *text = lyrics->synced[index].text;
            line_center(x, y + row, w, *text ? text : "♪",
                        distance == 0 ? ACCENT_BOLD : distance == 1 ? DIM : DARK);
        }
    } else if (lyrics->plain_len) {
        line_center(x, y, w, "Plain lyrics (no timestamps)", DARK);
        y++; h--;
        if (!h) return;
        size_t max_scroll = lyrics->plain_len > (size_t)h ? lyrics->plain_len - (size_t)h : 0;
        double fraction = app->duration > 0 ? app->position / app->duration : 0;
        if (fraction < 0) fraction = 0;
        if (fraction > 1) fraction = 1;
        size_t first = (size_t)round(max_scroll * fraction);
        for (int row = 0; row < h && first + (size_t)row < lyrics->plain_len; ++row)
            line_center(x, y + row, w, lyrics->plain[first + (size_t)row], DIM);
    }
}
static void draw_cava(App *app, int y, int h) {
    if (!app->config.show_visualizer) return;
    const char *glyphs[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    unsigned char bars[64] = {0};
    size_t bars_n = 0;
    pthread_mutex_lock(&app->cava.mutex);
    memcpy(bars, app->cava.bars, sizeof bars); bars_n = app->cava.count;
    pthread_mutex_unlock(&app->cava.mutex);
    for (int row = 0; row < h; row++) {
        erase(3, y + row, screen_cols - 6);
        cursor(3, y + row);
        if (!app->cava.installed) {
            if (row == 0) paint("install cava + pactl for the audio visualizer", DARK, screen_cols - 6);
            continue;
        }
        if (atomic_load(&app->cava.failed)) {
            if (row == 0) paint("Cava: isolated audio routing unavailable", DARK, screen_cols - 6);
            continue;
        }
        if (!atomic_load(&app->cava.ready)) {
            if (row == 0) paint("Cava: connecting to TMP audio...", DARK, screen_cols - 6);
            continue;
        }
        if (!bars_n) continue;
        int columns = (screen_cols - 6) / 2;
        if (columns > 120) columns = 120;
        for (int i = 0; i < columns; i++) {
            int value = bars[(size_t)i * bars_n / (size_t)columns];
            int block = (value - (4 - row) * 8);
            if (block < 0) block = 0;
            if (block > 8) block = 8;
            printf("%s%s ", row == 4 ? DARK : row > 1 ? GREEN : BRIGHT_GREEN, glyphs[block]);
        }
        fputs(RESET, stdout);
    }
}
static void draw_status(App *app, int y) {
    int x = 2, width = screen_cols - 4;
    erase(x, y, width); cursor(x, y);
    const char *shuffle = app->shuffle ? "shuffle on" : "shuffle off";
    char *right = sformat("vol %d%%   %s", app->volume, shuffle);
    int room = width - cell_width(right) - 2;
    if (room < 0) room = 0;
    char *left = NULL;
    if (app->current >= 0) {
        Track *t = &app->library.items[app->current];
        const char *icon = app->paused ? "⏸ " : "▶ ";
        char *title = clip(t->title, room > 5 ? (room * 2) / 3 : room);
        char *artist = clip(t->artist, room - cell_width(title) - cell_width(icon) - 2);
        left = sformat("%s%s  %s", icon, title, artist);
        free(title); free(artist);
    } else left = xstrdup("nothing playing");
    char *lcut = clip(left, room);
    printf("%s", app->current >= 0 ? GREEN : DARK);
    const char *p = strstr(lcut, " ");
    if (app->current >= 0 && p) {
        int prefix = (int)(p - lcut + 1);
        printf("%.*s" RESET BOLD "%s" RESET, prefix, lcut, p + 1);
    } else printf("%s" RESET, lcut);
    int padding = width - cell_width(lcut) - cell_width(right);
    for (int i = 0; i < padding; i++) putchar(' ');
    printf("%svol %d%%   " RESET "%s%s" RESET, DIM, app->volume, app->shuffle ? ACCENT_BOLD : DARK, shuffle);
    free(right); free(left); free(lcut);
}
static void draw_progress(App *app, int y) {
    int x = 2, width = screen_cols - 4;
    erase(x, y, width); cursor(x, y);
    char *elapsed = time_string(app->position);
    char *total = time_string(app->duration);
    char *begin = sformat(" %s ", elapsed);
    char *end = sformat(" %s ", total);
    int bar = width - cell_width(begin) - cell_width(end);
    if (bar < 1) bar = 1;
    double fraction = app->duration > 0 ? app->position / app->duration : 0;
    if (fraction < 0) fraction = 0;
    if (fraction > 1) fraction = 1;
    int filled = (int)floor(bar * fraction);
    printf(DIM "%s" RESET, begin);
    for (int i = 0; i < bar; ++i) printf("%s━", i < filled ? GREEN : DARK);
    printf(DIM "%s" RESET, end);
    free(elapsed); free(total); free(begin); free(end);
}
static void draw_hints(App *app, int y) {
    int x = 3, w = screen_cols - 6;
    erase(x, y, w); cursor(x, y);
    const char *hints = app->notice[0] ? app->notice :
        "Esc menu  ↑↓ browse  Enter play  ←→ seek  / search  [ ] lyrics  q quit";
    paint(hints, DARK, w);
}
static bool kitty_supported(void) {
    const char *term = getenv("TERM");
    const char *disable = getenv("TMP_NO_KITTY");
    return !(disable && !strcmp(disable, "1")) &&
        (getenv("KITTY_WINDOW_ID") || (term && strstr(term, "kitty")));
}
static int lyric_frame(const App *app, int height) {
    if (!app->lyrics_ready || !app->lyrics) return -1;
    const Lyrics *lyrics = app->lyrics;
    if (lyrics->synced_len) {
        size_t low = 0, high = lyrics->synced_len;
        while (low < high) {
            size_t mid = low + (high - low) / 2;
            if (lyrics->synced[mid].time <= lyric_time(app)) low = mid + 1;
            else high = mid;
        }
        return (int)low - 1;
    }
    size_t max_scroll = lyrics->plain_len > (size_t)height
        ? lyrics->plain_len - (size_t)height : 0;
    double fraction = app->duration > 0 ? app->position / app->duration : 0;
    if (fraction < 0) fraction = 0;
    if (fraction > 1) fraction = 1;
    return (int)round(max_scroll * fraction);
}

static void draw_player(App *app) {
    if (screen_cols < 46 || screen_rows < 14) {
        line_center(0, screen_rows / 2, screen_cols, "Resize terminal to show TMP", DARK);
        return;
    }
    int x = 2, y = 1, width = screen_cols - 4, height = screen_rows - 2;
    int top_h = height - 8;
    int left_w = width * 58 / 100 - 1;
    int right_x = x + left_w + 2, right_w = width - left_w - 2;
    int art_h_current = top_h * 44 / 100;
    if (art_h_current < 3) art_h_current = 3;
    const bool force = !cache.valid;
    bool list_changed = force || cache.selected != app->selected ||
        cache.list_top != app->list_top || cache.visible != app->visible ||
        cache.tracks != app->library.items || cache.visible_len != app->visible_len ||
        cache.view_generation != app->view_generation ||
        cache.current != app->current ||
        cache.search_open != app->search_open || strcmp(cache.search, app->search);
    if (list_changed) {
        draw_list(app, x, y, left_w, top_h);
        cache.selected = app->selected;
        cache.list_top = app->list_top;
        cache.visible = app->visible;
        cache.tracks = app->library.items;
        cache.visible_len = app->visible_len;
        cache.view_generation = app->view_generation;
        cache.search_open = app->search_open;
        snprintf(cache.search, sizeof cache.search, "%s", app->search);
    }
    const int lyrics_h = top_h - art_h_current;
    const int line = lyric_frame(app, lyrics_h);
    if (force || cache.lyrics != app->lyrics ||
        cache.lyrics_ready != app->lyrics_ready ||
        cache.current != app->current || cache.lyric_frame != line) {
        draw_lyrics(app, right_x, y + art_h_current, right_w, lyrics_h);
    }
    cache.lyrics = app->lyrics;
    cache.lyrics_ready = app->lyrics_ready;
    cache.lyric_frame = line;
    bool kitty = kitty_supported();
    bool art_changed = art_generation_last != app->generation || art_last != app->art ||
            art_x != right_x || art_y != y || art_w != right_w || art_h != art_h_current || kitty != kitty_last;
    if (art_changed) {
        if (kitty_last) fputs("\033_Ga=d,d=A,q=2;\033\\", stdout);
        for (int row = 0; row < art_h_current; row++) erase(right_x, y + row, right_w);
        if (app->config.show_artwork) art_draw(app, right_x, y, right_w, art_h_current, kitty);
        art_generation_last = app->generation;
        art_last = app->art;
        art_x = right_x; art_y = y; art_w = right_w; art_h = art_h_current; kitty_last = kitty;
    }
    if (app->config.show_visualizer &&
        (force || clock_millis() - cache.cava_draw_at >= 83)) {
        unsigned char bars[64] = {0};
        size_t count = 0;
        if (app->cava.installed) {
            pthread_mutex_lock(&app->cava.mutex);
            memcpy(bars, app->cava.bars, sizeof bars);
            count = app->cava.count;
            pthread_mutex_unlock(&app->cava.mutex);
        }
        bool ready = atomic_load(&app->cava.ready);
        bool failed = atomic_load(&app->cava.failed);
        if (force || cache.cava_installed != app->cava.installed ||
            cache.cava_ready != ready || cache.cava_failed != failed ||
            cache.bar_count != count || memcmp(cache.bars, bars, sizeof bars)) {
            draw_cava(app, y + top_h, 5);
            memcpy(cache.bars, bars, sizeof bars);
            cache.bar_count = count;
            cache.cava_installed = app->cava.installed;
            cache.cava_ready = ready;
            cache.cava_failed = failed;
        }
        cache.cava_draw_at = clock_millis();
    }
    if (force || cache.current != app->current || cache.generation != app->generation ||
        cache.volume != app->volume || cache.paused != app->paused ||
        cache.shuffle != app->shuffle) {
        draw_status(app, y + top_h + 5);
    }
    const int64_t elapsed = (int64_t)app->position;
    if (force || cache.current != app->current || cache.generation != app->generation ||
        cache.elapsed_second != elapsed || cache.duration != app->duration) {
        draw_progress(app, y + top_h + 6);
    }
    if (force || strcmp(cache.notice, app->notice)) {
        draw_hints(app, y + top_h + 7);
    }
    cache.current = app->current;
    cache.generation = app->generation;
    cache.volume = app->volume;
    cache.paused = app->paused;
    cache.shuffle = app->shuffle;
    cache.elapsed_second = elapsed;
    cache.duration = app->duration;
    snprintf(cache.notice, sizeof cache.notice, "%s", app->notice);
    cache.valid = true;
}
static void draw_menu(const App *app) {
    int w = screen_cols < 50 ? screen_cols : 50;
    int x = (screen_cols - w) / 2;
    int y = screen_rows / 2 - 5;
    if (y < 0) y = 0;
    line_center(x, y, w, "TMP", ACCENT_BOLD);
    const char *options[] = {app->menu_return == SCREEN_PLAYER ? "Resume music" : "Back", "Settings", "Quit"};
    for (int i = 0; i < 3; i++) {
        char *row = sformat("%s %s", i == app->menu_selected ? "›" : " ", options[i]);
        line_center(x, y + 2 + i * 2, w, row, i == app->menu_selected ? BLUE : RESET);
        free(row);
    }
    line_center(x, y + 9, w, "↑↓ select   Enter open   Esc back", DARK);
}
static void draw_settings(const App *app) {
    int w = screen_cols < 60 ? screen_cols : 60;
    int x = (screen_cols - w) / 2;
    int y = screen_rows / 2 - 9;
    if (y < 0) y = 0;
    line_center(x, y, w, "Settings", ACCENT_BOLD);
    char color[96], artwork[96], lyrics[96], visualizer[96], speed[96];
    if (app->config.terminal_color == 16)
        snprintf(color, sizeof color, "Accent               Terminal default");
    else
        snprintf(color, sizeof color, "Accent               Terminal color %d", app->config.terminal_color);
    snprintf(artwork, sizeof artwork, "Artwork              %s", app->config.show_artwork ? "On" : "Off");
    snprintf(lyrics, sizeof lyrics, "Lyrics               %s", app->config.show_lyrics ? "On" : "Off");
    snprintf(visualizer, sizeof visualizer, "Visualizer           %s", app->config.show_visualizer ? "On" : "Off");
    snprintf(speed, sizeof speed, "Scroll delay         %d ms", app->config.scroll_delay_ms);
    const char *options[] = {color, artwork, lyrics, visualizer, speed, "Back"};
    for (int i = 0; i < 6; ++i) {
        char *row = sformat("%s %s", i == app->settings_selected ? "›" : " ", options[i]);
        line_center(x, y + 2 + i * 2, w, row, i == app->settings_selected ? BLUE : RESET);
        free(row);
    }
    int preview_y = y + 14;
    if (preview_y < screen_rows) {
        cursor(x + (w - 33) / 2, preview_y);
        for (int i = 0; i < 16; ++i) {
            printf("\033[38;5;%dm%s" RESET, i,
                   i == app->config.terminal_color ? "◆ " : "● ");
        }
        fputs(RESET, stdout);
    }
    line_center(x, y + 16, w, "ANSI 0-15 colors from your terminal theme", DIM);
    line_center(x, y + 17, w, "↑↓ select   ←→ change   Enter select   Esc back", DARK);
}
static uint64_t static_mix(uint64_t hash, const char *text) {
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    return hash;
}
static uint64_t static_signature(const App *app) {
    uint64_t h = UINT64_C(1469598103934665603);
    const int fields[] = {
        (int)app->screen, (int)app->source_choice, app->login_focus, app->menu_selected,
        app->settings_selected, app->config.terminal_color, app->config.scroll_delay_ms,
        app->config.show_artwork, app->config.show_lyrics, app->config.show_visualizer,
        (int)app->menu_return
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        unsigned value = (unsigned)fields[i];
        for (int byte = 0; byte < 4; ++byte) {
            h = (h ^ (value & 255u)) * UINT64_C(1099511628211);
            value >>= 8;
        }
    }
    h = static_mix(h, app->notice);
    h = static_mix(h, app->loading);
    h = static_mix(h, app->login_url);
    h = static_mix(h, app->login_user);
    h = static_mix(h, app->login_pass);
    return h;
}
void ui_draw(App *app) {
    theme_update(&app->config);
    struct winsize wins = {0};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &wins) < 0) return;
    if (!wins.ws_col || !wins.ws_row) return;
    screen_cols = wins.ws_col;
    screen_rows = wins.ws_row;
    static uint64_t last_static_signature;
    bool screen_changed = size_last_w != screen_cols || size_last_h != screen_rows ||
                          screen_last != app->screen;
    if (app->screen != SCREEN_PLAYER) {
        uint64_t signature = static_signature(app);
        if (!screen_changed && signature == last_static_signature) return;
        last_static_signature = signature;
        clear_full();
    } else if (screen_changed) clear_full();
    if (screen_changed) {
        size_last_w = screen_cols; size_last_h = screen_rows;
        screen_last = app->screen;
    }
    switch (app->screen) {
        case SCREEN_SOURCE: draw_source(app); break;
        case SCREEN_LOGIN: draw_login(app); break;
        case SCREEN_LOADING: draw_loading(app); break;
        case SCREEN_PLAYER: draw_player(app); break;
        case SCREEN_MENU: draw_menu(app); break;
        case SCREEN_SETTINGS: draw_settings(app); break;
    }
    fputs(RESET, stdout);
    fflush(stdout);
}
