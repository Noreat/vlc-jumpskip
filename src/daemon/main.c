#include <curl/curl.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "jsmn.h"
#include "jumpskip/cache.h"
#include "jumpskip/config.h"
#include "jumpskip/media.h"
#include "jumpskip/providers.h"
#include "jumpskip/resolve.h"
#include "jumpskip/segment.h"
#include "jumpskip/util.h"
#include "jumpskip/version.h"

#define MAX_TOKENS 512
#define MAX_PATH_LEN 2048

typedef struct {
    char *base_url;
    char *password;
    double interval;
    bool once;
    bool dry_run;
    bool allow_fetch;
    bool skip_types[JS_SEG_KIND_COUNT];
} daemon_options;

typedef struct {
    char *data;
    size_t length;
} http_buffer;

typedef struct {
    bool valid;
    double position;
    double duration;
    char   state[16];
    char   filename[MAX_PATH_LEN];
    char   title[512];
} vlc_status;

static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userdata)
{
    size_t total = size * nmemb;
    http_buffer *target = userdata;
    char *grown = realloc(target->data, target->length + total + 1);
    if (!grown)
        return 0;
    target->data = grown;
    memcpy(target->data + target->length, contents, total);
    target->length += total;
    target->data[target->length] = '\0';
    return total;
}

static int http_get(const daemon_options *options, const char *path, http_buffer *out)
{
    memset(out, 0, sizeof(*out));
    char *url = js_asprintf("%s%s", options->base_url, path);
    if (!url)
        return -1;

    CURL *curl = curl_easy_init();
    if (!curl) {
        free(url);
        return -1;
    }
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "vlc-jumpskipd/0.1");

    char *userpwd = NULL;
    if (options->password && *options->password) {
        userpwd = js_asprintf(":%s", options->password);
        if (userpwd)
            curl_easy_setopt(curl, CURLOPT_USERPWD, userpwd);
    }

    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    free(userpwd);
    free(url);

    if (code != CURLE_OK) {
        js_log(JS_LOG_WARN, "VLC request failed: %s", curl_easy_strerror(code));
        free(out->data);
        memset(out, 0, sizeof(*out));
        return -1;
    }
    if (status < 200 || status >= 300) {
        js_log(JS_LOG_WARN, "VLC returned HTTP %ld", status);
        free(out->data);
        memset(out, 0, sizeof(*out));
        return -1;
    }
    return 0;
}

static int token_skip(const jsmntok_t *tokens, int count, int index)
{
    if (index < 0 || index >= count)
        return count;
    const jsmntok_t *token = &tokens[index];
    int next = index + 1;
    if (token->type == JSMN_OBJECT) {
        for (int i = 0; i < token->size; i++) {
            next = token_skip(tokens, count, next);
            next = token_skip(tokens, count, next);
        }
        return next;
    }
    if (token->type == JSMN_ARRAY) {
        for (int i = 0; i < token->size; i++)
            next = token_skip(tokens, count, next);
        return next;
    }
    return next;
}

static int token_find(const char *json, const jsmntok_t *tokens, int count, int index,
                      const char *key)
{
    if (index < 0 || index >= count || tokens[index].type != JSMN_OBJECT)
        return -1;
    size_t key_length = strlen(key);
    int next = index + 1;
    for (int i = 0; i < tokens[index].size; i++) {
        if (next >= count)
            return -1;
        const jsmntok_t *key_token = &tokens[next];
        int value = next + 1;
        if (key_token->type == JSMN_STRING &&
            (size_t)(key_token->end - key_token->start) == key_length &&
            strncmp(json + key_token->start, key, key_length) == 0)
            return value;
        next = token_skip(tokens, count, value);
    }
    return -1;
}

static int json_path(const char *json, const jsmntok_t *tokens, int count, const char *path)
{
    int index = 0;
    const char *cursor = path;
    while (*cursor) {
        const char *dot = strchr(cursor, '.');
        size_t length = dot ? (size_t)(dot - cursor) : strlen(cursor);
        char key[64];
        if (length == 0 || length >= sizeof(key))
            return -1;
        memcpy(key, cursor, length);
        key[length] = '\0';
        index = token_find(json, tokens, count, index, key);
        if (index < 0)
            return -1;
        if (!dot)
            return index;
        cursor = dot + 1;
    }
    return index;
}

static bool json_number(const char *json, const jsmntok_t *tokens, int count,
                        const char *path, double *out)
{
    int index = json_path(json, tokens, count, path);
    if (index < 0 || tokens[index].type != JSMN_PRIMITIVE)
        return false;
    char text[64];
    int length = tokens[index].end - tokens[index].start;
    if (length <= 0 || length >= (int)sizeof(text))
        return false;
    memcpy(text, json + tokens[index].start, (size_t)length);
    text[length] = '\0';
    char *end = NULL;
    double value = strtod(text, &end);
    if (end == text)
        return false;
    *out = value;
    return true;
}

static bool json_string(const char *json, const jsmntok_t *tokens, int count,
                        const char *path, char *out, size_t out_size)
{
    int index = json_path(json, tokens, count, path);
    if (index < 0 || tokens[index].type != JSMN_STRING || out_size == 0)
        return false;
    size_t length = (size_t)(tokens[index].end - tokens[index].start);
    if (length >= out_size)
        length = out_size - 1;
    memcpy(out, json + tokens[index].start, length);
    out[length] = '\0';
    return true;
}

static int read_status(const daemon_options *options, vlc_status *status)
{
    http_buffer body;
    if (http_get(options, "/requests/status.json", &body) != 0)
        return -1;

    jsmn_parser parser;
    jsmntok_t tokens[MAX_TOKENS];
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, body.data, body.length, tokens, MAX_TOKENS);
    if (count < 1) {
        free(body.data);
        js_log(JS_LOG_WARN, "VLC returned invalid JSON");
        return -1;
    }

    memset(status, 0, sizeof(*status));
    json_string(body.data, tokens, count, "state", status->state, sizeof(status->state));
    json_number(body.data, tokens, count, "time", &status->position);
    json_number(body.data, tokens, count, "length", &status->duration);
    json_string(body.data, tokens, count, "information.category.meta.filename",
                status->filename, sizeof(status->filename));
    json_string(body.data, tokens, count, "information.category.meta.title",
                status->title, sizeof(status->title));
    free(body.data);

    status->valid = status->filename[0] != '\0' || status->title[0] != '\0';
    return 0;
}

static void media_copy(js_media *dst, const js_media *src)
{
    js_media_init(dst);
    if (src->title)
        dst->title = js_strdup(src->title);
    if (src->imdb)
        dst->imdb = js_strdup(src->imdb);
    dst->year = src->year;
    dst->season = src->season;
    dst->episode = src->episode;
    dst->tmdb = src->tmdb;
    dst->tvdb = src->tvdb;
    dst->mal = src->mal;
    dst->is_tv = src->is_tv;
    dst->duration = src->duration;
}

static void append_segments(js_segment **target, size_t *count, const js_segment *source,
                            size_t source_count)
{
    if (source_count == 0)
        return;
    js_segment *grown = realloc(*target, (*count + source_count) * sizeof(**target));
    if (!grown)
        return;
    *target = grown;
    memcpy(*target + *count, source, source_count * sizeof(**target));
    *count += source_count;
}

static int fetch_segments(const js_config *config, const js_media *media,
                          js_entry *entry)
{
    js_provider_list list;
    if (js_provider_list_for_media(&config->providers, media, &list) != 0)
        return -1;

    int ok = 0;
    for (size_t i = 0; i < list.count; i++) {
        js_provider_result result;
        memset(&result, 0, sizeof(result));
        if (js_providers_query(media, list.names[i], &config->providers, &result) != 0) {
            js_log(JS_LOG_WARN, "%s: %s", list.names[i], result.error);
            free(result.segments);
            continue;
        }
        ok++;
        append_segments(&entry->segments, &entry->segment_count, result.segments,
                        result.segment_count);
        free(result.segments);
    }
    js_provider_list_free(&list);
    js_segments_sort(entry->segments, entry->segment_count);
    return ok > 0 ? 0 : -1;
}

static bool kind_enabled(const daemon_options *options, js_segment_kind kind)
{
    return kind >= 0 && kind < JS_SEG_KIND_COUNT && options->skip_types[kind];
}

static int seek_to(const daemon_options *options, double position)
{
    char path[128];
    snprintf(path, sizeof(path), "/requests/status.json?command=seek&val=%.3f", position);
    http_buffer body;
    if (http_get(options, path, &body) != 0)
        return -1;
    free(body.data);
    return 0;
}

static void usage(FILE *out)
{
    fprintf(out,
        "usage: jumpskipd [options]\n"
        "\n"
        "options:\n"
        "  --url URL          VLC HTTP base url (default http://127.0.0.1:8080)\n"
        "  --password PW      VLC http-password\n"
        "  --interval SEC     poll interval (default 0.5)\n"
        "  --config PATH      config file\n"
        "  --cache-dir DIR    cache directory\n"
        "  --types LIST       segment kinds to skip (default intro,recap,outro)\n"
        "  --no-fetch         never contact providers, cache only\n"
        "  --once             poll a single time\n"
        "  --dry-run          log decisions without seeking\n"
        "  -v, --verbose      debug logging\n"
        "  --version          print the version\n");
}

static int parse_types(daemon_options *options, const char *list)
{
    for (int i = 0; i < JS_SEG_KIND_COUNT; i++)
        options->skip_types[i] = false;
    char *copy = js_strdup(list);
    if (!copy)
        return -1;
    char *cursor = copy;
    while (cursor && *cursor) {
        char *comma = strchr(cursor, ',');
        if (comma)
            *comma = '\0';
        char *name = js_trim(cursor);
        js_segment_kind kind;
        if (js_segment_kind_parse(name, &kind))
            options->skip_types[kind] = true;
        else
            js_log(JS_LOG_WARN, "unknown segment type: %s", name);
        cursor = comma ? comma + 1 : NULL;
    }
    free(copy);
    return 0;
}

int main(int argc, char **argv)
{
    daemon_options options;
    memset(&options, 0, sizeof(options));
    options.base_url = js_strdup("http://127.0.0.1:8080");
    options.interval = 0.5;
    options.allow_fetch = true;
    const char *config_path_arg = NULL;
    const char *cache_dir_arg = NULL;
    int log_level = JS_LOG_INFO;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--url") && i + 1 < argc) {
            free(options.base_url);
            options.base_url = js_strdup(argv[++i]);
        } else if (!strcmp(arg, "--password") && i + 1 < argc) {
            free(options.password);
            options.password = js_strdup(argv[++i]);
        } else if (!strcmp(arg, "--interval") && i + 1 < argc) {
            options.interval = strtod(argv[++i], NULL);
            if (!(options.interval > 0.05))
                options.interval = 0.5;
        } else if (!strcmp(arg, "--config") && i + 1 < argc) {
            config_path_arg = argv[++i];
        } else if (!strcmp(arg, "--cache-dir") && i + 1 < argc) {
            cache_dir_arg = argv[++i];
        } else if (!strcmp(arg, "--types") && i + 1 < argc) {
            if (parse_types(&options, argv[++i]) != 0)
                return 1;
        } else if (!strcmp(arg, "--no-fetch")) {
            options.allow_fetch = false;
        } else if (!strcmp(arg, "--once")) {
            options.once = true;
        } else if (!strcmp(arg, "--dry-run")) {
            options.dry_run = true;
        } else if (!strcmp(arg, "-v") || !strcmp(arg, "--verbose")) {
            log_level = JS_LOG_DEBUG;
        } else if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            usage(stdout);
            free(options.base_url);
            return 0;
        } else if (!strcmp(arg, "--version")) {
            printf("jumpskipd %s\n", JUMPSKIP_VERSION);
            free(options.base_url);
            return 0;
        } else {
            fprintf(stderr, "jumpskipd: unknown option %s\n", arg);
            usage(stderr);
            free(options.base_url);
            return 1;
        }
    }
    js_log_set_level(log_level);

    if (!options.skip_types[JS_SEG_INTRO] && !options.skip_types[JS_SEG_RECAP] &&
        !options.skip_types[JS_SEG_OUTRO] && !options.skip_types[JS_SEG_PREVIEW] &&
        !options.skip_types[JS_SEG_POST_CREDITS]) {
        options.skip_types[JS_SEG_INTRO] = true;
        options.skip_types[JS_SEG_RECAP] = true;
        options.skip_types[JS_SEG_OUTRO] = true;
    }

    js_config config;
    js_config_init(&config);
    char *config_path = config_path_arg ? js_strdup(config_path_arg) : js_config_default_path();
    if (js_config_load(&config, config_path) != 0) {
        free(config_path);
        js_config_free(&config);
        free(options.base_url);
        free(options.password);
        return 1;
    }
    free(config_path);

    char *cache_dir = NULL;
    if (cache_dir_arg) {
        cache_dir = js_strdup(cache_dir_arg);
    } else if (config.cache_dir && *config.cache_dir) {
        cache_dir = (config.cache_dir[0] == '~') ? js_expand_home(config.cache_dir)
                                               : js_strdup(config.cache_dir);
    } else {
        cache_dir = js_default_cache_dir();
    }
    if (!cache_dir) {
        fprintf(stderr, "jumpskipd: cannot determine cache directory\n");
        return 1;
    }
    js_cache *cache = js_cache_open(cache_dir);
    free(cache_dir);
    if (!cache) {
        fprintf(stderr, "jumpskipd: cannot open cache\n");
        js_config_free(&config);
        free(options.base_url);
        free(options.password);
        return 1;
    }

    char current_key[256] = "";
    js_segment *segments = NULL;
    size_t segment_count = 0;
    int last_skipped = -1;
    double last_skip_at = 0.0;
    time_t last_skip_wall = 0;

    CURLcode global = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (global != CURLE_OK) {
        fprintf(stderr, "jumpskipd: curl init failed\n");
        return 1;
    }

    for (;;) {
        vlc_status status;
        if (read_status(&options, &status) != 0 || !status.valid ||
            strcmp(status.state, "playing") != 0) {
            if (options.once)
                break;
            struct timespec delay = {0, (long)(options.interval * 1e9)};
            nanosleep(&delay, NULL);
            continue;
        }

        js_media media;
        js_media_init(&media);
        if (js_identify_path(status.filename[0] ? status.filename : status.title,
                             status.title, &media) != 0) {
            js_media_free(&media);
            if (options.once)
                break;
            struct timespec delay = {0, (long)(options.interval * 1e9)};
            nanosleep(&delay, NULL);
            continue;
        }
        media.duration = status.duration;
        if (options.allow_fetch && !media.imdb) {
            js_resolve_config resolver;
            js_resolve_config_init(&resolver);
            resolver.tmdb_key = config.providers.tmdb_key;
            resolver.timeout_sec = config.providers.timeout_sec;
            js_resolve_media(&media, &resolver);
        }
        char *key = js_media_key(&media);
        if (!key) {
            js_media_free(&media);
            if (options.once)
                break;
            struct timespec delay = {0, (long)(options.interval * 1e9)};
            nanosleep(&delay, NULL);
            continue;
        }

        if (strcmp(key, current_key) != 0) {
            snprintf(current_key, sizeof(current_key), "%s", key);
            free(segments);
            segments = NULL;
            segment_count = 0;
            last_skipped = -1;
            last_skip_at = 0.0;
            last_skip_wall = 0;

            js_entry entry;
            js_entry_init(&entry);
            int result = js_cache_lookup(cache, &media, js_now_sec(), &entry);
            if (result != 0) {
                segments = entry.segments;
                segment_count = entry.segment_count;
                entry.segments = NULL;
                entry.segment_count = 0;
            }
            js_entry_free(&entry);

            if (segment_count == 0 && options.allow_fetch) {
                js_entry fresh;
                js_entry_init(&fresh);
                fresh.key = js_strdup(key);
                media_copy(&fresh.media, &media);
                if (fetch_segments(&config, &media, &fresh) == 0) {
                    fresh.fetched_at = js_now_sec();
                    int days = fresh.segment_count > 0 ? config.ttl_days : config.empty_ttl_days;
                    fresh.expires_at = days > 0 ? fresh.fetched_at + (int64_t)days * 86400
                                                : INT64_MAX;
                    js_cache_store(cache, &fresh);
                    segments = fresh.segments;
                    segment_count = fresh.segment_count;
                    fresh.segments = NULL;
                    fresh.segment_count = 0;
                }
                js_entry_free(&fresh);
            }
            js_log(JS_LOG_INFO, "%s: %zu segment(s)", key, segment_count);
        }

        if (segment_count > 0) {
            int index = js_match_position(segments, segment_count, status.position,
                                          config.epsilon);
            if (index >= 0 && kind_enabled(&options, segments[index].kind)) {
                bool within_guard = false;
                if (last_skipped == index) {
                    time_t now = time(NULL);
                    if (status.position < last_skip_at - 0.5 && now - last_skip_wall < 3)
                        within_guard = true;
                }
                if (!within_guard) {
                    js_log(JS_LOG_INFO, "skip %s %.1f -> %.1f",
                           js_segment_kind_name(segments[index].kind),
                           status.position, segments[index].end);
                    if (!options.dry_run && seek_to(&options, segments[index].end) == 0) {
                        last_skipped = index;
                        last_skip_at = status.position;
                        last_skip_wall = time(NULL);
                    }
                }
            }
        }

        free(key);
        js_media_free(&media);

        if (options.once)
            break;
        struct timespec delay = {0, (long)(options.interval * 1e9)};
        nanosleep(&delay, NULL);
    }

    free(segments);
    js_cache_close(cache);
    js_config_free(&config);
    free(options.base_url);
    free(options.password);
    curl_global_cleanup();
    return 0;
}
