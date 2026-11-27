#include "tmp.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <json-c/json.h>

static bool music_ext(const char *path) {
    const char *p = strrchr(path, '.');
    if (!p) return false;
    const char *extensions[] = {".mp3", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".wav", ".wma"};
    for (size_t i = 0; i < sizeof extensions / sizeof *extensions; i++)
        if (!strcasecmp(p, extensions[i])) return true;
    return false;
}
static json_object *probe(const char *path) {
    char *argv[] = {"ffprobe", "-v", "error", "-show_entries",
        "format=duration:format_tags:stream_tags", "-of", "json", "-i", (char *)path, NULL};
    unsigned char *data = NULL; size_t len = 0;
    if (run_capture(argv, &data, &len, 6000, 256 * 1024) != 0) return NULL;
    json_object *obj = json_tokener_parse((char *)data);
    free(data);
    return obj;
}
static char *tag(json_object *metadata, const char *name) {
    if (!metadata) return NULL;
    json_object *o = NULL;
    json_object_object_foreach(metadata, key, value) {
        if (!strcasecmp(key, name) && json_object_is_type(value, json_type_string))
            return xstrdup(json_object_get_string(value));
    }
    if (json_object_object_get_ex(metadata, name, &o) && json_object_is_type(o, json_type_string))
        return xstrdup(json_object_get_string(o));
    return NULL;
}
static char *file_stem(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    char *stem = xstrdup(name);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    return stem;
}
static Track parse_track(const char *path) {
    Track track = {0};
    track.path = xstrdup(path);
    json_object *o = probe(path);
    json_object *format = NULL, *tags = NULL, *duration = NULL;
    if (o && json_object_object_get_ex(o, "format", &format)) {
        json_object_object_get_ex(format, "tags", &tags);
        if (json_object_object_get_ex(format, "duration", &duration))
            track.duration = atof(json_object_get_string(duration));
    }
    // Some containers expose metadata on the audio stream rather than format.
    if (!tags && o) {
        json_object *streams = NULL;
        if (json_object_object_get_ex(o, "streams", &streams) &&
            json_object_is_type(streams, json_type_array) && json_object_array_length(streams)) {
            json_object *first = json_object_array_get_idx(streams, 0);
            json_object_object_get_ex(first, "tags", &tags);
        }
    }
    track.title = tag(tags, "title");
    track.artist = tag(tags, "artist");
    if (!track.artist) track.artist = tag(tags, "album_artist");
    track.album = tag(tags, "album");
    char *n = tag(tags, "track");
    if (n) { track.number = atoi(n); free(n); }
    char *disc = tag(tags, "disc");
    if (disc) { track.disc = atoi(disc); free(disc); }
    if (!track.title) track.title = file_stem(path);
    if (!track.artist) track.artist = xstrdup("Unknown");
    if (!track.album) track.album = xstrdup("Unknown");
    if (o) json_object_put(o);
    return track;
}
static int track_compare(const void *left, const void *right) {
    const Track *a = left, *b = right;
    int n = strcasecmp(a->artist, b->artist);
    if (n) return n;
    n = strcasecmp(a->album, b->album);
    if (n) return n;
    if (a->disc != b->disc) return (a->disc > b->disc) - (a->disc < b->disc);
    if (a->number != b->number) return (a->number > b->number) - (a->number < b->number);
    return strcasecmp(a->title, b->title);
}
static void walk(const char *path, Library *lib, unsigned depth) {
    if (depth > 64) return;
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char *child = path_join(path, entry->d_name);
        struct stat st;
        // Never follow symlink loops during recursive scans.
        if (lstat(child, &st) == 0) {
            if (S_ISDIR(st.st_mode)) walk(child, lib, depth + 1);
            else if (S_ISREG(st.st_mode) && music_ext(child)) library_add(lib, parse_track(child));
        }
        free(child);
    }
    closedir(dir);
}
Library *local_scan(const char *root) {
    struct stat st;
    if (stat(root, &st) < 0 || !S_ISDIR(st.st_mode)) return NULL;
    Library *lib = xmalloc(sizeof(*lib));
    walk(root, lib, 0);
    qsort(lib->items, lib->len, sizeof(Track), track_compare);
    return lib;
}
static unsigned char *read_bytes(const char *path, size_t *len, size_t limit) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) < 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > limit) { fclose(f); return NULL; }
    rewind(f);
    unsigned char *data = xmalloc((size_t)sz + 1);
    *len = fread(data, 1, (size_t)sz, f);
    fclose(f);
    return data;
}
Artwork *local_artwork(const char *path) {
    // Prefer embedded APIC/FLAC/MP4 artwork. Fall back to a sidecar cover.
    char *argv[] = {"ffmpeg", "-v", "error", "-i", (char *)path, "-map", "0:v:0", "-frames:v", "1",
        "-f", "image2pipe", "-vcodec", "png", "-", NULL};
    unsigned char *out = NULL; size_t n = 0;
    if (run_capture(argv, &out, &n, 5000, 8 * 1024 * 1024) == 0) {
        Artwork *embedded = art_decode(out, n);
        free(out);
        if (embedded) return embedded;
    }
    char *dir = xstrdup(path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0; else { free(dir); dir = xstrdup("."); }
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *item;
        while ((item = readdir(d))) {
            char *stem = xstrdup(item->d_name);
            char *dot = strrchr(stem, '.');
            bool correct = dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"));
            if (dot) *dot = 0;
            correct = correct && (!strcasecmp(stem, "cover") || !strcasecmp(stem, "folder") ||
                        !strcasecmp(stem, "front") || !strcasecmp(stem, "album"));
            free(stem);
            if (correct) {
                char *file = path_join(dir, item->d_name);
                size_t len = 0;
                unsigned char *data = read_bytes(file, &len, 8 * 1024 * 1024);
                free(file);
                Artwork *art = data ? art_decode(data, len) : NULL;
                free(data);
                if (art) { closedir(d); free(dir); return art; }
            }
        }
        closedir(d);
    }
    free(dir);
    return NULL;
}

Lyrics *local_lyrics(const Track *track) {
    char *sidecar = xstrdup(track->path);
    char *last = strrchr(sidecar, '.');
    if (last) strcpy(last, ".lrc"); else { free(sidecar); sidecar = sformat("%s.lrc", track->path); }
    char *text = read_text(sidecar, 1024 * 1024);
    free(sidecar);
    Lyrics *lyrics = text ? lyrics_parse(text) : NULL;
    free(text);
    if (lyrics) return lyrics;
    json_object *o = probe(track->path);
    if (o) {
        json_object *format = NULL, *tags = NULL;
        if (json_object_object_get_ex(o, "format", &format) &&
            json_object_object_get_ex(format, "tags", &tags)) {
            char *raw = tag(tags, "lyrics");
            if (!raw) raw = tag(tags, "unsyncedlyrics");
            if (!raw) raw = tag(tags, "©lyr");
            if (raw) { lyrics = lyrics_parse(raw); free(raw); }
        }
        json_object_put(o);
    }
    return lyrics ? lyrics : lyrics_lrclib(track);
}
