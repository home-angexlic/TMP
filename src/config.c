#include "tmp.h"
#include <json-c/json.h>
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool config_valid_accent(const char *hex) {
    if (!hex || strlen(hex) != 7 || hex[0] != '#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!isxdigit((unsigned char)hex[i])) return false;
    return true;
}
static char *config_base(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] == '/') return xstrdup(xdg);
    return home_path(".config");
}

static char *config_dir(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] == '/') return path_join(xdg, "tmp");
    return home_path(".config/tmp");
}

static char *config_file(void) {
    char *dir = config_dir();
    char *path = path_join(dir, "config.json");
    free(dir);
    return path;
}

void config_save_defaults(const Config *config) {
    char *base = config_base();
    char *dir = config_dir();
    char *path = config_file();
    if (mkdir(base, 0700) == 0 || errno == EEXIST) {
        if (mkdir(dir, 0700) == 0 || errno == EEXIST) {
        struct stat st;
        if (lstat(dir, &st) == 0 && S_ISDIR(st.st_mode)) {
            json_object *root = json_object_new_object();
            json_object_object_add(root, "music_directory", json_object_new_string(config->music_directory));
            json_object_object_add(root, "show_artwork", json_object_new_boolean(config->show_artwork));
            json_object_object_add(root, "show_lyrics", json_object_new_boolean(config->show_lyrics));
            json_object_object_add(root, "show_visualizer", json_object_new_boolean(config->show_visualizer));
            json_object_object_add(root, "scroll_delay_ms", json_object_new_int(config->scroll_delay_ms));
            json_object_object_add(root, "color_scheme", json_object_new_int(config->color_scheme));
            json_object_object_add(root, "custom_accent", json_object_new_string(config->custom_accent));
            (void)write_private(path, json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY));
            json_object_put(root);
        }
        }
    }
    free(base);
    free(dir);
    free(path);
}

void config_load(Config *config) {
    *config = (Config){
        .music_directory = xstrdup("~/Music"),
        .show_artwork = true,
        .show_lyrics = true,
        .show_visualizer = true,
        .scroll_delay_ms = 100,
        .color_scheme = 0,
        .custom_accent = "#9fc5d4",
    };
    char *path = config_file();
    char *text = read_text(path, 64 * 1024);
    if (!text) {
        if (access(path, F_OK) != 0 && errno == ENOENT) config_save_defaults(config);
        free(path);
        return;
    }
    free(path);
    json_object *root = json_tokener_parse(text);
    free(text);
    if (!root || !json_object_is_type(root, json_type_object)) {
        if (root) json_object_put(root);
        return;
    }
    json_object *value = NULL;
    if (json_object_object_get_ex(root, "music_directory", &value) &&
        json_object_is_type(value, json_type_string)) {
        const char *directory = json_object_get_string(value);
        if (directory && *directory) {
            free(config->music_directory);
            config->music_directory = xstrdup(directory);
        }
    }
    const struct { const char *key; bool *field; } options[] = {
        {"show_artwork", &config->show_artwork},
        {"show_lyrics", &config->show_lyrics},
        {"show_visualizer", &config->show_visualizer},
    };
    for (size_t i = 0; i < sizeof options / sizeof options[0]; i++) {
        if (json_object_object_get_ex(root, options[i].key, &value) &&
            json_object_is_type(value, json_type_boolean))
            *options[i].field = json_object_get_boolean(value);
    }
    if (json_object_object_get_ex(root, "scroll_delay_ms", &value) &&
        json_object_is_type(value, json_type_int)) {
        int delay = json_object_get_int(value);
        if (delay >= 0 && delay <= 1000) config->scroll_delay_ms = delay;
    }
    if (json_object_object_get_ex(root, "color_scheme", &value) &&
        json_object_is_type(value, json_type_int)) {
        int scheme = json_object_get_int(value);
        if (scheme >= 0 && scheme <= 6) config->color_scheme = scheme;
    }
    if (json_object_object_get_ex(root, "custom_accent", &value) &&
        json_object_is_type(value, json_type_string)) {
        const char *color = json_object_get_string(value);
        if (config_valid_accent(color)) snprintf(config->custom_accent, sizeof config->custom_accent, "%s", color);
    }
    json_object_put(root);
}

void config_free(Config *config) {
    free(config->music_directory);
    config->music_directory = NULL;
}
