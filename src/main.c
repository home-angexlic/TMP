#include "tmp.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

#define K_UP 1001
#define K_DOWN 1002
#define K_LEFT 1003
#define K_RIGHT 1004
#define K_ESC 1005
#define K_ENTER 1006
#define K_BACKSPACE 1007
#define K_TAB 1008

static App app;
static volatile sig_atomic_t interrupted;
static void signal_exit(int signo) { (void)signo; interrupted = 1; }
static void key_codepoint(App *a, unsigned long code) {
    if (code == 3) { app_key(a, 3); return; }
    if (code == 57350) { app_key(a, K_LEFT); return; }
    if (code == 57351) { app_key(a, K_RIGHT); return; }
    if (code == 57352) { app_key(a, K_UP); return; }
    if (code == 57353) { app_key(a, K_DOWN); return; }
    if (code == 13 || code == 10) { app_key(a, K_ENTER); return; }
    if (code == 9) { app_key(a, K_TAB); return; }
    if (code == 127 || code == 8) { app_key(a, K_BACKSPACE); return; }
    if (code == 27) { app_key(a, K_ESC); return; }
    if (code < 32 || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return;
    if (code < 0x80) { app_key(a, (int)code); return; }
    unsigned char utf8[4]; size_t n;
    if (code < 0x800) {
        utf8[0] = 0xc0 | (unsigned char)(code >> 6);
        utf8[1] = 0x80 | (unsigned char)(code & 63);
        n = 2;
    } else if (code < 0x10000) {
        utf8[0] = 0xe0 | (unsigned char)(code >> 12);
        utf8[1] = 0x80 | (unsigned char)((code >> 6) & 63);
        utf8[2] = 0x80 | (unsigned char)(code & 63);
        n = 3;
    } else {
        utf8[0] = 0xf0 | (unsigned char)(code >> 18);
        utf8[1] = 0x80 | (unsigned char)((code >> 12) & 63);
        utf8[2] = 0x80 | (unsigned char)((code >> 6) & 63);
        utf8[3] = 0x80 | (unsigned char)(code & 63);
        n = 4;
    }
    for (size_t i = 0; i < n; ++i) app_key(a, utf8[i]);
}
static void key_csi(App *a, const char *sequence) {
    size_t len = strlen(sequence);
    if (!len) return;
    char last = sequence[len - 1];
    if (last == 'A') { app_key(a, K_UP); return; }
    if (last == 'B') { app_key(a, K_DOWN); return; }
    if (last == 'C') { app_key(a, K_RIGHT); return; }
    if (last == 'D') { app_key(a, K_LEFT); return; }
    if (last != 'u') return;
    char *end = NULL;
    unsigned long code = strtoul(sequence, &end, 10);
    if (end == sequence || (*end != ';' && *end != ':' && *end != 'u')) return;
    const char *mod = strchr(end, ';');
    const char *event = mod ? strchr(mod + 1, ':') : NULL;
    if (event && strtoul(event + 1, NULL, 10) == 3) return;
    key_codepoint(a, code);
}
static void key_raw_byte(App *a, unsigned char byte) {
    static unsigned char pending[4];
    static size_t used, needed;
    if (needed) {
        if ((byte & 0xc0) == 0x80) {
            pending[used++] = byte;
            if (used == needed) {
                for (size_t i = 0; i < used; ++i) app_key(a, pending[i]);
                used = needed = 0;
            }
            return;
        }
        used = needed = 0;
    }
    if (byte < 0x80) { key_codepoint(a, byte); return; }
    if (byte >= 0xc2 && byte <= 0xdf) needed = 2;
    else if (byte >= 0xe0 && byte <= 0xef) needed = 3;
    else if (byte >= 0xf0 && byte <= 0xf4) needed = 4;
    else return;
    pending[0] = byte;
    used = 1;
}
static void read_keypress(App *a) {
    unsigned char input = 0;
    if (read(STDIN_FILENO, &input, 1) != 1) return;
    if (input != 27) { key_raw_byte(a, input); return; }
    struct pollfd fd = { .fd = STDIN_FILENO, .events = POLLIN };
    if (poll(&fd, 1, 25) <= 0) { app_key(a, K_ESC); return; }
    unsigned char next = 0;
    if (read(STDIN_FILENO, &next, 1) != 1) { app_key(a, K_ESC); return; }
    if (next != '[') { app_key(a, K_ESC); key_codepoint(a, next); return; }
    char seq[128]; size_t used = 0;
    while (used < sizeof seq - 1 && poll(&fd, 1, 25) > 0) {
        unsigned char c;
        if (read(STDIN_FILENO, &c, 1) != 1) break;
        seq[used++] = (char)c;
        if (c >= '@' && c <= '~' && !(used == 1 && c == '<')) break;
    }
    seq[used] = '\0';
    if (!used) return;
    if (used == 1) {
        switch (seq[0]) {
            case 'A': app_key(a, K_UP); return;
            case 'B': app_key(a, K_DOWN); return;
            case 'C': app_key(a, K_RIGHT); return;
            case 'D': app_key(a, K_LEFT); return;
            default: break;
        }
    }
    if (seq[0] == '<') {
        int button = 0, x = 0, y = 0;
        if (sscanf(seq + 1, "%d;%d;%d", &button, &x, &y) == 3) {
            if (button == 64) app_mouse(a, -1);
            else if (button == 65) app_mouse(a, 1);
        }
        return;
    }
    key_csi(a, seq);
}
static int self_test(void) {
    Lyrics *parsed = lyrics_parse("[00:01.00]First\n[00:02.30][00:03.10]Second\n");
    if (!parsed || parsed->synced_len != 3 || parsed->synced[0].time != 1.0) return 1;
    lyrics_free(parsed);
    Lyrics *plain = lyrics_parse("Hello\nWorld");
    if (!plain || plain->plain_len != 2) return 1;
    lyrics_free(plain);
    char *str = time_string(125);
    int good = !strcmp(str, "2:05");
    free(str);
    if (!good) return 1;
    App login = {0};
    login.screen = SCREEN_LOGIN;
    key_csi(&login, "104u");
    key_csi(&login, "116u");
    app_key(&login, K_TAB);
    key_csi(&login, "233u");
    app_key(&login, K_TAB);
    key_csi(&login, "112u");
    key_csi(&login, "97;1:3u");
    if (strcmp(login.login_url, "ht") || strcmp(login.login_user, "é") ||
        strcmp(login.login_pass, "p")) return 1;
    app_key(&login, K_BACKSPACE);
    if (login.login_pass[0]) return 1;
    key_csi(&login, "57353u");
    if (login.login_focus != 0) return 1;
    key_csi(&login, "1;5B");
    if (login.login_focus != 1) return 1;
    key_csi(&login, "57352u");
    if (login.login_focus != 0) return 1;
    Lyrics *offset = lyrics_parse("[00:02.00]First\n[offset:+750]\n[00:01.50]Second\n");
    if (!offset || offset->synced_len != 2 ||
        fabs(offset->synced[0].time - 0.75) > 0.0001 ||
        fabs(offset->synced[1].time - 1.25) > 0.0001) return 1;
    lyrics_free(offset);
    Lyrics *negative = lyrics_parse("[offset:-500]\n[00:01.00]Late\n");
    if (!negative || negative->synced_len != 1 ||
        fabs(negative->synced[0].time - 1.5) > 0.0001) return 1;
    lyrics_free(negative);
    Lyrics sorted = {0};
    sorted.synced = xmalloc(2 * sizeof(LyricLine));
    sorted.synced_len = 2;
    sorted.synced[0] = (LyricLine){10, xstrdup("later")};
    sorted.synced[1] = (LyricLine){2, xstrdup("earlier")};
    lyrics_sort(&sorted);
    if (sorted.synced[0].time != 2 || sorted.synced[1].time != 10) return 1;
    free(sorted.synced[0].text); free(sorted.synced[1].text); free(sorted.synced);
    App timing = {0};
    timing.screen = SCREEN_PLAYER;
    timing.current = 0;
    timing.lyrics = lyrics_parse("[00:02.00]One\n");
    app_key(&timing, '[');
    if (fabs(timing.lyric_offset - 0.25) > 0.0001) return 1;
    app_key(&timing, ']');
    if (fabs(timing.lyric_offset) > 0.0001) return 1;
    app_key(&timing, '[');
    app_key(&timing, '\\');
    if (fabs(timing.lyric_offset) > 0.0001) return 1;
    lyrics_free(timing.lyrics);
    Library *artists = xmalloc(sizeof *artists);
    library_add(artists, (Track){.title=xstrdup("Two"), .artist=xstrdup("Beta"), .album=xstrdup("B"), .number=2});
    library_add(artists, (Track){.title=xstrdup("Two"), .artist=xstrdup("Alpha"), .album=xstrdup("A"), .number=2});
    library_add(artists, (Track){.title=xstrdup("One"), .artist=xstrdup("Beta"), .album=xstrdup("B"), .number=1});
    library_add(artists, (Track){.title=xstrdup("One"), .artist=xstrdup("Alpha"), .album=xstrdup("A"), .number=1});
    library_sort(artists);
    if (artists->len != 4 ||
        strcmp(artists->items[0].artist, "Alpha") ||
        strcmp(artists->items[0].title, "One") ||
        strcmp(artists->items[1].artist, "Alpha") ||
        strcmp(artists->items[2].artist, "Beta") ||
        strcmp(artists->items[2].title, "One")) return 1;
    free_library(artists);
    App menu = {0};
    menu.screen = SCREEN_PLAYER;
    app_key(&menu, K_ESC);
    if (menu.screen != SCREEN_MENU || menu.menu_return != SCREEN_PLAYER) return 1;
    app_key(&menu, K_DOWN);
    app_key(&menu, K_ENTER);
    if (menu.screen != SCREEN_SETTINGS || menu.settings_selected != 0) return 1;
    app_key(&menu, K_ESC);
    if (menu.screen != SCREEN_MENU) return 1;
    app_key(&menu, K_ESC);
    if (menu.screen != SCREEN_PLAYER) return 1;
    if (menu.config.terminal_color != 0) return 1;
    menu.config.terminal_color = 6;
    if (menu.config.terminal_color < 0 || menu.config.terminal_color > 16) return 1;
    menu.screen = SCREEN_SETTINGS;
    menu.settings_selected = 5;
    app_key(&menu, K_DOWN);
    if (menu.settings_selected != 0) return 1;
    app_key(&menu, K_UP);
    if (menu.settings_selected != 5) return 1;
    puts("TMP C tests passed");
    return 0;
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        puts("TMP | Terminal Music Player\n\nUsage: tmp\nMusic directory: TMP_MUSIC=/path tmp\n\nControls: ↑↓ select, Enter play, Space pause, ←→ seek, x shuffle, n/p skip, / search, q quit");
        return 0;
    }
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fputs("tmp needs an interactive terminal\n", stderr);
        return 1;
    }
    signal(SIGINT, signal_exit);
    signal(SIGTERM, signal_exit);
    if (ui_init() < 0) { perror("terminal setup"); return 1; }
    atexit(ui_close);
    app_init(&app);
    while (app.running && !interrupted) {
        app_tick(&app);
        ui_draw(&app);
        struct pollfd fd = { .fd = STDIN_FILENO, .events = POLLIN };
        int delay = app.screen == SCREEN_PLAYER && app.config.show_visualizer ? 16 : 50;
        if (poll(&fd, 1, delay) > 0 && (fd.revents & POLLIN)) read_keypress(&app);
    }
    app_shutdown(&app);
    return 0;
}
