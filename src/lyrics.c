#include "tmp.h"
#include <ctype.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

void lyrics_free(Lyrics *l) {
    if (!l) return;
    for (size_t i = 0; i < l->synced_len; ++i) free(l->synced[i].text);
    for (size_t i = 0; i < l->plain_len; ++i) free(l->plain[i]);
    free(l->synced); free(l->plain); free(l);
}
static int by_time(const void *a, const void *b) {
    const LyricLine *left = a, *right = b;
    return (left->time > right->time) - (left->time < right->time);
}
Lyrics *lyrics_parse(const char *text) {
    if (!text || !*text) return NULL;
    Lyrics *l = xmalloc(sizeof *l);
    char *copy = xstrdup(text);
    char *save = NULL;
    for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t used = 0;
        double stamps[32]; size_t count = 0;
        // Multiple [mm:ss.xxx] tags per line are valid in LRC.
        while (line[used] == '[' && count < 32) {
            unsigned minutes = 0; double seconds = 0; int consumed = 0;
            if (sscanf(line + used, "[%u:%lf]%n", &minutes, &seconds, &consumed) != 2 || consumed <= 0 ||
                seconds < 0 || seconds >= 60 || minutes > 10000) break;
            stamps[count++] = minutes * 60.0 + seconds;
            used += (size_t)consumed;
        }
        if (count) {
            for (size_t i = 0; i < count; i++) {
                l->synced = realloc(l->synced, (l->synced_len + 1) * sizeof(LyricLine));
                l->synced[l->synced_len++] = (LyricLine){stamps[i], xstrdup(line + used)};
            }
        } else if (*line && line[0] != '[') {
            l->plain = realloc(l->plain, (l->plain_len + 1) * sizeof(char *));
            l->plain[l->plain_len++] = xstrdup(line);
        }
    }
    free(copy);
    if (l->synced_len) {
        qsort(l->synced, l->synced_len, sizeof(LyricLine), by_time);
        for (size_t i = 0; i < l->plain_len; ++i) free(l->plain[i]);
        free(l->plain); l->plain = NULL; l->plain_len = 0;
    }
    if (!l->synced_len && !l->plain_len) { lyrics_free(l); return NULL; }
    return l;
}
Lyrics *lyrics_lrclib(const Track *track) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    char *artist = curl_easy_escape(curl, track->artist ? track->artist : "", 0);
    char *title = curl_easy_escape(curl, track->title ? track->title : "", 0);
    char *album = curl_easy_escape(curl, track->album ? track->album : "", 0);
    char *url = sformat("https://lrclib.net/api/get?artist_name=%s&track_name=%s&album_name=%s&duration=%u",
        artist ? artist : "", title ? title : "", album ? album : "", (unsigned)(track->duration > 0 ? track->duration : 0));
    curl_free(artist); curl_free(title); curl_free(album); curl_easy_cleanup(curl);
    size_t len = 0;
    unsigned char *bytes = http_bytes(url, &len, 1024 * 1024);
    free(url);
    if (!bytes) return NULL;
    json_object *obj = json_tokener_parse((char *)bytes);
    free(bytes);
    if (!obj) return NULL;
    Lyrics *l = NULL;
    json_object *v = NULL;
    if (json_object_object_get_ex(obj, "syncedLyrics", &v) && json_object_is_type(v, json_type_string))
        l = lyrics_parse(json_object_get_string(v));
    if (!l && json_object_object_get_ex(obj, "plainLyrics", &v) && json_object_is_type(v, json_type_string))
        l = lyrics_parse(json_object_get_string(v));
    json_object_put(obj);
    return l;
}
