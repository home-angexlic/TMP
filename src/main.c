#include "tmp.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
static void read_keypress(App *a) {
    unsigned char input[256] = {0};
    ssize_t n = read(STDIN_FILENO, input, 1);
    if (n <= 0) return;
    if (input[0] == 27) {
        struct pollfd fd = { .fd = STDIN_FILENO, .events = POLLIN };
        if (poll(&fd, 1, 25) <= 0) { app_key(a, K_ESC); return; }
        n = read(STDIN_FILENO, input + 1, 1);
        if (n <= 0) { app_key(a, K_ESC); return; }
        if (input[1] != '[') { app_key(a, K_ESC); return; }
        if (poll(&fd, 1, 25) <= 0) { app_key(a, K_ESC); return; }
        n = read(STDIN_FILENO, input + 2, 1);
        if (n <= 0) return;
        switch (input[2]) {
            case 'A': app_key(a, K_UP); return;
            case 'B': app_key(a, K_DOWN); return;
            case 'C': app_key(a, K_RIGHT); return;
            case 'D': app_key(a, K_LEFT); return;
            case '<': {
                size_t used = 3;
                while (used < sizeof(input) - 1 && poll(&fd, 1, 10) > 0) {
                    ssize_t nr = read(STDIN_FILENO, input + used, 1);
                    if (nr <= 0) break;
                    if (input[used] == 'M' || input[used] == 'm') { used++; break; }
                    used++;
                }
                int button = 0, x = 0, y = 0;
                if (sscanf((char *)input + 3, "%d;%d;%d", &button, &x, &y) == 3) {
                    if (button == 64) app_mouse(a, -1);
                    else if (button == 65) app_mouse(a, 1);
                }
                return;
            }
            default: {
                // Ignore mouse/terminal query replies and modified escape sequences.
                while (poll(&fd, 1, 2) > 0) {
                    char c;
                    if (read(STDIN_FILENO, &c, 1) <= 0 || (c >= '@' && c <= '~')) break;
                }
                return;
            }
        }
    }
    if (input[0] == 13 || input[0] == 10) app_key(a, K_ENTER);
    else if (input[0] == 9) app_key(a, K_TAB);
    else if (input[0] == 127 || input[0] == 8) app_key(a, K_BACKSPACE);
    else app_key(a, input[0]);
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
        if (poll(&fd, 1, 50) > 0 && (fd.revents & POLLIN)) read_keypress(&app);
    }
    app_shutdown(&app);
    return 0;
}
