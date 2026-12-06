#include "tmp.h"
#include <curl/curl.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <sys/random.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct { unsigned char *data; size_t len, cap, limit; } CurlBuffer;
static size_t curl_write(void *bytes, size_t unit, size_t count, void *userdata) {
    CurlBuffer *buf = userdata;
    size_t n = unit * count;
    if (!n || n > buf->limit || buf->len > buf->limit - n) return 0;
    if (buf->len + n + 1 > buf->cap) {
        size_t cap = (buf->len + n + 1) * 2;
        unsigned char *next = realloc(buf->data, cap);
        if (!next) return 0;
        buf->data = next; buf->cap = cap;
    }
    memcpy(buf->data + buf->len, bytes, n);
    buf->len += n;
    buf->data[buf->len] = 0;
    return n;
}
unsigned char *http_bytes(const char *url, size_t *len, size_t limit) {
    *len = 0;
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    CurlBuffer buf = { .limit = limit };
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "tmp-terminal-music-player/2.0");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (code != CURLE_OK || status < 200 || status >= 300 || !buf.data) {
        free(buf.data);
        return NULL;
    }
    *len = buf.len;
    return buf.data;
}
static char *json_str(json_object *obj, const char *key, const char *fallback) {
    json_object *v = NULL;
    if (obj && json_object_object_get_ex(obj, key, &v) && v && !json_object_is_type(v, json_type_null))
        return xstrdup(json_object_get_string(v));
    return xstrdup(fallback);
}
static double json_num(json_object *o, const char *key) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v)) return 0;
    return json_object_get_double(v);
}
void credentials_free(Credentials *c) {
    if (!c) return;
    free(c->url); free(c->user); free(c->salt); free(c->token); free(c);
}
Credentials *credentials_new(const char *url, const char *user, const char *password) {
    Credentials *c = xmalloc(sizeof *c);
    char random[6];
    if (getrandom(random, sizeof random, 0) != sizeof random) {
        credentials_free(c); return NULL;
    }
    c->salt = xmalloc(13);
    for (size_t i = 0; i < sizeof random; ++i)
        sprintf(c->salt + i * 2, "%02x", (unsigned char)random[i]);
    char *message = sformat("%s%s", password, c->salt);
    unsigned char digest[EVP_MAX_MD_SIZE]; unsigned int digest_len = 0;
    if (!EVP_Digest(message, strlen(message), digest, &digest_len, EVP_md5(), NULL) || digest_len != 16) {
        free(message); credentials_free(c); return NULL;
    }
    free(message);
    c->token = xmalloc(33);
    for (unsigned i = 0; i < digest_len; ++i) sprintf(c->token + i * 2, "%02x", digest[i]);
    const bool scheme = !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8);
    c->url = scheme ? xstrdup(url) : sformat("https://%s", url);
    size_t n = strlen(c->url);
    while (n && c->url[n - 1] == '/') c->url[--n] = 0;
    c->user = xstrdup(user);
    return c;
}
void credentials_store(const Credentials *c) {
    json_object *o = json_object_new_object();
    json_object_object_add(o, "url", json_object_new_string(c->url));
    json_object_object_add(o, "user", json_object_new_string(c->user));
    json_object_object_add(o, "salt", json_object_new_string(c->salt));
    json_object_object_add(o, "token", json_object_new_string(c->token));
    char *path = home_path(".tmp-login.json");
    write_private(path, json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
    json_object_put(o); free(path);
}
Credentials *credentials_load(void) {
    char *path = home_path(".tmp-login.json");
    char *text = read_text(path, 8192);
    free(path);
    if (!text) return NULL;
    json_object *o = json_tokener_parse(text);
    free(text);
    if (!o) return NULL;
    Credentials *c = xmalloc(sizeof *c);
    c->url = json_str(o, "url", ""); c->user = json_str(o, "user", "");
    c->salt = json_str(o, "salt", ""); c->token = json_str(o, "token", "");
    json_object_put(o);
    if (!*c->url || !*c->user || !*c->salt || !*c->token) { credentials_free(c); return NULL; }
    return c;
}
void credentials_remove(void) { char *p = home_path(".tmp-login.json"); unlink(p); free(p); }

static char *endpoint(const Credentials *c, const char *name, const char *extra) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    char *user = curl_easy_escape(curl, c->user, 0);
    char *salt = curl_easy_escape(curl, c->salt, 0);
    char *token = curl_easy_escape(curl, c->token, 0);
    char *url = sformat("%s/rest/%s?u=%s&t=%s&s=%s&v=1.16.1&c=tmp&f=json%s%s",
        c->url, name, user ? user : "", token ? token : "", salt ? salt : "",
        extra && *extra ? "&" : "", extra ? extra : "");
    curl_free(user); curl_free(salt); curl_free(token);
    curl_easy_cleanup(curl);
    return url;
}
static json_object *nav_api(const Credentials *c, const char *name, const char *extra, char **error) {
    char *url = endpoint(c, name, extra);
    if (!url) return NULL;
    size_t len = 0;
    unsigned char *bytes = http_bytes(url, &len, 24 * 1024 * 1024);
    free(url);
    if (!bytes) { if (error) *error = xstrdup("Server unavailable or network error"); return NULL; }
    json_object *root = json_tokener_parse((char *)bytes);
    free(bytes);
    json_object *response = NULL, *status = NULL;
    if (!root || !json_object_object_get_ex(root, "subsonic-response", &response) ||
        !json_object_object_get_ex(response, "status", &status) ||
        strcmp(json_object_get_string(status), "ok")) {
        if (error) {
            json_object *err = NULL, *msg = NULL;
            if (response && json_object_object_get_ex(response, "error", &err) &&
                json_object_object_get_ex(err, "message", &msg)) *error = xstrdup(json_object_get_string(msg));
            else *error = xstrdup("Invalid Navidrome login / API response");
        }
        if (root) json_object_put(root);
        return NULL;
    }
    json_object_get(response);
    json_object_put(root);
    return response;
}
Library *nav_load(const Credentials *c, char **error) {
    json_object *ping = nav_api(c, "ping", NULL, error);
    if (!ping) return NULL;
    json_object_put(ping);
    Library *lib = xmalloc(sizeof *lib);
    for (size_t offset = 0; offset < 10000000; offset += 500) {
        char *params = sformat("query=&artistCount=0&albumCount=0&songCount=500&songOffset=%zu", offset);
        json_object *res = nav_api(c, "search3", params, error);
        free(params);
        if (!res) { free_library(lib); return NULL; }
        json_object *data = NULL, *array = NULL;
        if (!json_object_object_get_ex(res, "searchResult3", &data) ||
            !json_object_object_get_ex(data, "song", &array) ||
            !json_object_is_type(array, json_type_array)) { json_object_put(res); break; }
        size_t count = json_object_array_length(array);
        for (size_t i = 0; i < count; ++i) {
            json_object *row = json_object_array_get_idx(array, i);
            Track t = {0};
            t.id = json_str(row, "id", "");
            if (!*t.id) { free_track(&t); continue; }
            t.title = json_str(row, "title", "?");
            t.artist = json_str(row, "artist", "Unknown");
            t.album = json_str(row, "album", "Unknown");
            t.duration = json_num(row, "duration");
            t.number = (int)json_num(row, "track");
            t.disc = (int)json_num(row, "discNumber");
            library_add(lib, t);
        }
        json_object_put(res);
        if (count < 500) break;
    }
    library_sort(lib);
    return lib;
}
char *nav_stream_url(const Credentials *c, const char *id) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    char *quoted = curl_easy_escape(curl, id, 0);
    char *extra = sformat("id=%s", quoted ? quoted : "");
    char *url = endpoint(c, "stream", extra);
    curl_free(quoted); curl_easy_cleanup(curl); free(extra);
    return url;
}
Artwork *nav_artwork(const Credentials *c, const char *id) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    char *quoted = curl_easy_escape(curl, id, 0);
    char *extra = sformat("id=%s&size=600", quoted ? quoted : "");
    char *url = endpoint(c, "getCoverArt", extra);
    curl_free(quoted); curl_easy_cleanup(curl); free(extra);
    if (!url) return NULL;
    size_t len = 0;
    unsigned char *bytes = http_bytes(url, &len, 8 * 1024 * 1024);
    free(url);
    Artwork *art = bytes ? art_decode(bytes, len) : NULL;
    free(bytes);
    return art;
}
Lyrics *nav_lyrics(const Credentials *c, const char *id) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    char *quoted = curl_easy_escape(curl, id, 0);
    char *extra = sformat("id=%s", quoted ? quoted : "");
    json_object *res = nav_api(c, "getLyricsBySongId", extra, NULL);
    curl_free(quoted); curl_easy_cleanup(curl); free(extra);
    if (!res) return NULL;
    json_object *list = NULL, *items = NULL;
    Lyrics *lyrics = NULL;
    if (json_object_object_get_ex(res, "lyricsList", &list) &&
        json_object_object_get_ex(list, "structuredLyrics", &items) &&
        json_object_is_type(items, json_type_array)) {
        for (int synced = 1; synced >= 0 && !lyrics; synced--) {
            size_t n = json_object_array_length(items);
            for (size_t i = 0; i < n && !lyrics; i++) {
                json_object *obj = json_object_array_get_idx(items, i), *v = NULL, *lines = NULL;
                if (!json_object_object_get_ex(obj, "synced", &v) || json_object_get_boolean(v) != synced ||
                    !json_object_object_get_ex(obj, "line", &lines) || !json_object_is_type(lines, json_type_array)) continue;
                size_t count = json_object_array_length(lines);
                if (!count) continue;
                lyrics = xmalloc(sizeof *lyrics);
                if (synced) lyrics->synced = xmalloc(count * sizeof(LyricLine));
                else lyrics->plain = xmalloc(count * sizeof(char *));
                for (size_t j = 0; j < count; ++j) {
                    json_object *line = json_object_array_get_idx(lines, j);
                    char *value = json_str(line, "value", "");
                    if (synced) lyrics->synced[lyrics->synced_len++] = (LyricLine){json_num(line, "start") / 1000.0, value};
                    else lyrics->plain[lyrics->plain_len++] = value;
                }
            }
        }
    }
    json_object_put(res);
    lyrics_sort(lyrics);
    return lyrics;
}
