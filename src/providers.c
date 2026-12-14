/*
 * Provider layer: turns a media identity into provider URLs, performs a single
 * HTTP request per provider and normalizes the JSON payload into segments.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/providers.h"
#include "jumpskip/util.h"

#include <ctype.h>
#include <curl/curl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jsmn.h"

#define JS_HTTP_BODY_LIMIT      ((size_t)4 * 1024u * 1024u)
#define JS_HTTP_CONNECT_TIMEOUT 4
#define JS_HTTP_DEFAULT_TIMEOUT 8

#define JS_DEFAULT_PRIORITY       "introdb,theintrodb,skipdb"
#define JS_DEFAULT_PRIORITY_ANIME "aniskip,introdb,theintrodb,skipdb"

static const char *const js_provider_names[] = {
    "introdb",
    "theintrodb",
    "skipdb",
    "aniskip",
};

/* ------------------------------------------------------------------ */
/* Segment collection                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    js_segment *items;
    size_t      count;
    size_t      capacity;
    bool        failed;
} segment_buffer;

static void segment_buffer_free(segment_buffer *buffer)
{
    free(buffer->items);
    buffer->items = NULL;
    buffer->count = 0;
    buffer->capacity = 0;
    buffer->failed = false;
}

static int segment_buffer_add(segment_buffer *buffer, js_segment_kind kind,
                              double start, double end)
{
    if (buffer->count == buffer->capacity) {
        size_t next = buffer->capacity ? buffer->capacity * 2 : 8;
        js_segment *grown = realloc(buffer->items, next * sizeof *grown);
        if (!grown)
            return -1;
        buffer->items = grown;
        buffer->capacity = next;
    }
    js_segment *slot = &buffer->items[buffer->count++];
    memset(slot, 0, sizeof *slot);
    slot->kind = kind;
    slot->start = start;
    slot->end = end;
    return 0;
}

static void collect_span(segment_buffer *buffer, js_segment_kind kind,
                         double start, double end)
{
    if (segment_buffer_add(buffer, kind, start, end) != 0)
        buffer->failed = true;
}

/* ------------------------------------------------------------------ */
/* Minimal JSON document over jsmn                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *json;
    size_t      length;
    jsmntok_t  *tokens;
    int        *ends;      /* index one past the subtree rooted at a token */
    int         count;
} json_document;

static void json_document_free(json_document *doc)
{
    free(doc->tokens);
    free(doc->ends);
    memset(doc, 0, sizeof *doc);
}

/*
 * Precomputes the end index of every token subtree in one forward pass so that
 * callers can skip a value without knowing the jsmn token layout by heart.
 */
static int compute_ends(json_document *doc)
{
    int count = doc->count;
    int *frame_token = malloc((size_t)count * sizeof *frame_token);
    int *frame_left = malloc((size_t)count * sizeof *frame_left);
    if (!frame_token || !frame_left) {
        free(frame_token);
        free(frame_left);
        return -1;
    }

    int depth = 0;
    int idx = 0;
    while (idx < count) {
        const jsmntok_t *token = &doc->tokens[idx];
        if (token->type == JSMN_OBJECT || token->type == JSMN_ARRAY) {
            int children = token->type == JSMN_OBJECT ? token->size * 2 : token->size;
            if (children > 0) {
                frame_token[depth] = idx;
                frame_left[depth] = children;
                depth++;
                idx++;
                continue;
            }
        }
        doc->ends[idx] = idx + 1;
        idx++;
        while (depth > 0) {
            frame_left[depth - 1]--;
            if (frame_left[depth - 1] > 0)
                break;
            doc->ends[frame_token[depth - 1]] = idx;
            depth--;
        }
    }

    free(frame_token);
    free(frame_left);
    return (idx == count && depth == 0) ? 0 : -1;
}

static int json_document_init(json_document *doc, const char *json, size_t length)
{
    memset(doc, 0, sizeof *doc);
    if (!json || length == 0)
        return -1;

    jsmn_parser parser;
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, json, length, NULL, 0);
    if (count < 1)
        return -1;

    doc->tokens = calloc((size_t)count, sizeof *doc->tokens);
    doc->ends = malloc((size_t)count * sizeof *doc->ends);
    if (!doc->tokens || !doc->ends) {
        json_document_free(doc);
        return -1;
    }

    jsmn_init(&parser);
    int parsed = jsmn_parse(&parser, json, length, doc->tokens, (unsigned int)count);
    if (parsed != count) {
        json_document_free(doc);
        return -1;
    }

    doc->json = json;
    doc->length = length;
    doc->count = count;

    if (compute_ends(doc) != 0 || doc->tokens[0].type != JSMN_OBJECT ||
        doc->ends[0] != count) {
        json_document_free(doc);
        return -1;
    }
    return 0;
}

static bool token_equals(const json_document *doc, int idx, const char *text)
{
    if (idx < 0 || idx >= doc->count)
        return false;
    const jsmntok_t *token = &doc->tokens[idx];
    if (token->type != JSMN_STRING && token->type != JSMN_PRIMITIVE)
        return false;
    size_t length = (size_t)(token->end - token->start);
    return strlen(text) == length &&
           memcmp(doc->json + token->start, text, length) == 0;
}

static bool token_number(const json_document *doc, int idx, double *out)
{
    if (idx < 0 || idx >= doc->count)
        return false;
    const jsmntok_t *token = &doc->tokens[idx];
    if (token->type != JSMN_PRIMITIVE)
        return false;
    size_t length = (size_t)(token->end - token->start);
    char buffer[64];
    if (length == 0 || length >= sizeof buffer)
        return false;
    memcpy(buffer, doc->json + token->start, length);
    buffer[length] = '\0';

    char *tail = NULL;
    errno = 0;
    double value = strtod(buffer, &tail);
    if (tail != buffer + length || errno == ERANGE)
        return false;
    *out = value;
    return true;
}

static bool token_bool(const json_document *doc, int idx, bool *out)
{
    if (token_equals(doc, idx, "true")) {
        *out = true;
        return true;
    }
    if (token_equals(doc, idx, "false")) {
        *out = false;
        return true;
    }
    return false;
}

static bool json_is_object(const json_document *doc, int idx)
{
    return idx >= 0 && idx < doc->count && doc->tokens[idx].type == JSMN_OBJECT;
}

static bool json_is_array(const json_document *doc, int idx)
{
    return idx >= 0 && idx < doc->count && doc->tokens[idx].type == JSMN_ARRAY;
}

static int find_field_index(const json_document *doc, int object, const char *key)
{
    if (!json_is_object(doc, object))
        return -1;
    int pairs = doc->tokens[object].size;
    int kid = object + 1;
    for (int pair = 0; pair < pairs; pair++) {
        int value = kid + 1;
        if (token_equals(doc, kid, key))
            return value;
        kid = doc->ends[value];
    }
    return -1;
}

static bool find_field(const json_document *doc, int object, const char *key,
                       double *out)
{
    int value = find_field_index(doc, object, key);
    return value >= 0 && token_number(doc, value, out);
}

/* ------------------------------------------------------------------ */
/* Payload parsing                                                     */
/* ------------------------------------------------------------------ */

struct key_kind {
    const char     *key;
    js_segment_kind kind;
};

static bool read_span(const json_document *doc, int object, double *start,
                      double *end)
{
    if (!json_is_object(doc, object))
        return false;

    double value = 0.0;
    bool have_start = false;
    bool have_end = false;

    if (find_field(doc, object, "start_sec", &value)) {
        *start = value;
        have_start = true;
    } else if (find_field(doc, object, "start_ms", &value)) {
        *start = value / 1000.0;
        have_start = true;
    }

    if (find_field(doc, object, "end_sec", &value)) {
        *end = value;
        have_end = true;
    } else if (find_field(doc, object, "end_ms", &value)) {
        *end = value / 1000.0;
        have_end = true;
    }

    return have_start && have_end;
}

static bool read_interval(const json_document *doc, int object, double *start,
                          double *end)
{
    if (!json_is_object(doc, object))
        return false;
    bool have_start = find_field(doc, object, "startTime", start);
    bool have_end = find_field(doc, object, "endTime", end);
    return have_start && have_end;
}

static void collect_value(const json_document *doc, int value,
                          js_segment_kind kind, bool skip_zero,
                          segment_buffer *buffer);

static void collect_object(const json_document *doc, int object,
                           js_segment_kind kind, bool skip_zero,
                           segment_buffer *buffer)
{
    double start = 0.0;
    double end = 0.0;
    if (!read_span(doc, object, &start, &end))
        return;
    if (skip_zero && start == 0.0 && end == 0.0)
        return;
    collect_span(buffer, kind, start, end);
}

static void collect_value(const json_document *doc, int value,
                          js_segment_kind kind, bool skip_zero,
                          segment_buffer *buffer)
{
    if (json_is_array(doc, value)) {
        int elements = doc->tokens[value].size;
        int element = value + 1;
        for (int idx = 0; idx < elements; idx++) {
            int next = doc->ends[element];
            if (json_is_object(doc, element))
                collect_object(doc, element, kind, skip_zero, buffer);
            element = next;
        }
        return;
    }
    if (json_is_object(doc, value))
        collect_object(doc, value, kind, skip_zero, buffer);
}

static int parse_flat_object(const json_document *doc, int object,
                             const struct key_kind *kinds, size_t kind_count,
                             bool skip_zero, segment_buffer *buffer)
{
    if (!json_is_object(doc, object))
        return 0;

    int pairs = doc->tokens[object].size;
    int kid = object + 1;
    for (int pair = 0; pair < pairs; pair++) {
        int value = kid + 1;
        for (size_t idx = 0; idx < kind_count; idx++) {
            if (token_equals(doc, kid, kinds[idx].key)) {
                collect_value(doc, value, kinds[idx].kind, skip_zero, buffer);
                break;
            }
        }
        kid = doc->ends[value];
    }
    return buffer->failed ? -1 : 0;
}

static const struct key_kind introdb_kinds[] = {
    {"intro",        JS_SEG_INTRO},
    {"recap",        JS_SEG_RECAP},
    {"outro",        JS_SEG_OUTRO},
    {"post_credits", JS_SEG_POST_CREDITS},
};

static const struct key_kind theintrodb_kinds[] = {
    {"intro",   JS_SEG_INTRO},
    {"recap",   JS_SEG_RECAP},
    {"credits", JS_SEG_OUTRO},
    {"preview", JS_SEG_PREVIEW},
};

static const struct key_kind skipdb_kinds[] = {
    {"intro",   JS_SEG_INTRO},
    {"recap",   JS_SEG_RECAP},
    {"outro",   JS_SEG_OUTRO},
    {"preview", JS_SEG_PREVIEW},
};

static bool aniskip_kind(const json_document *doc, int idx, js_segment_kind *kind)
{
    if (token_equals(doc, idx, "op") || token_equals(doc, idx, "mixed-op")) {
        *kind = JS_SEG_INTRO;
        return true;
    }
    if (token_equals(doc, idx, "ed") || token_equals(doc, idx, "mixed-ed")) {
        *kind = JS_SEG_OUTRO;
        return true;
    }
    if (token_equals(doc, idx, "recap")) {
        *kind = JS_SEG_RECAP;
        return true;
    }
    return false;
}

static int parse_aniskip(const json_document *doc, segment_buffer *buffer)
{
    bool found = true;
    int found_idx = find_field_index(doc, 0, "found");
    if (found_idx >= 0 && !token_bool(doc, found_idx, &found))
        found = true;   /* unusable flag: fall back to the results list */
    if (!found)
        return 0;

    int results = find_field_index(doc, 0, "results");
    if (results < 0 || !json_is_array(doc, results))
        return 0;

    int elements = doc->tokens[results].size;
    int element = results + 1;
    for (int idx = 0; idx < elements; idx++) {
        int next = doc->ends[element];
        if (json_is_object(doc, element)) {
            js_segment_kind kind;
            int type_idx = find_field_index(doc, element, "skipType");
            if (type_idx >= 0 && aniskip_kind(doc, type_idx, &kind)) {
                int interval = find_field_index(doc, element, "interval");
                double start = 0.0;
                double end = 0.0;
                if (read_interval(doc, interval, &start, &end))
                    collect_span(buffer, kind, start, end);
            }
        }
        element = next;
    }
    return buffer->failed ? -1 : 0;
}

static int parse_payload(const char *provider, const json_document *doc,
                         segment_buffer *buffer)
{
    if (strcmp(provider, "introdb") == 0) {
        return parse_flat_object(doc, 0, introdb_kinds,
                                 sizeof introdb_kinds / sizeof introdb_kinds[0],
                                 false, buffer);
    }
    if (strcmp(provider, "theintrodb") == 0) {
        return parse_flat_object(doc, 0, theintrodb_kinds,
                                 sizeof theintrodb_kinds / sizeof theintrodb_kinds[0],
                                 false, buffer);
    }
    if (strcmp(provider, "skipdb") == 0) {
        int segments = find_field_index(doc, 0, "segments");
        if (segments < 0)
            return 0;
        return parse_flat_object(doc, segments, skipdb_kinds,
                                 sizeof skipdb_kinds / sizeof skipdb_kinds[0],
                                 true, buffer);
    }
    return parse_aniskip(doc, buffer);
}

/* ------------------------------------------------------------------ */
/* Result helpers                                                      */
/* ------------------------------------------------------------------ */

static void copy_name(char *destination, size_t size, const char *source)
{
    if (size == 0)
        return;
    snprintf(destination, size, "%s", source ? source : "");
}

static bool provider_known(const char *name)
{
    if (!name)
        return false;
    for (size_t idx = 0; idx < sizeof js_provider_names / sizeof js_provider_names[0]; idx++) {
        if (strcmp(name, js_provider_names[idx]) == 0)
            return true;
    }
    return false;
}

static void normalize_segments(segment_buffer *buffer, double duration,
                               const char *provider)
{
    size_t kept = 0;
    for (size_t idx = 0; idx < buffer->count; idx++) {
        js_segment segment = buffer->items[idx];
        if (!(segment.end > segment.start) || segment.start < 0.0)
            continue;
        if (duration > 0.0 && segment.end > duration + 1.0)
            segment.end = duration;
        if (!(segment.end > segment.start))
            continue;
        copy_name(segment.provider, sizeof segment.provider, provider);
        buffer->items[kept++] = segment;
    }
    buffer->count = kept;
}

int js_provider_parse_response(const char *provider, const char *json,
                               size_t length, double duration,
                               js_provider_result *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof *out);

    if (!provider_known(provider)) {
        snprintf(out->error, sizeof out->error, "unknown provider");
        return -1;
    }
    copy_name(out->name, sizeof out->name, provider);

    json_document doc;
    if (json_document_init(&doc, json, length) != 0) {
        snprintf(out->error, sizeof out->error, "invalid JSON response");
        return -1;
    }

    segment_buffer buffer;
    memset(&buffer, 0, sizeof buffer);
    int rc = parse_payload(provider, &doc, &buffer);
    json_document_free(&doc);

    if (rc != 0) {
        segment_buffer_free(&buffer);
        snprintf(out->error, sizeof out->error, "invalid JSON response");
        return -1;
    }

    normalize_segments(&buffer, duration, provider);
    out->segments = buffer.items;
    out->segment_count = buffer.count;
    buffer.items = NULL;
    buffer.count = 0;
    out->ok = true;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

void js_provider_config_init(js_provider_config *config)
{
    if (!config)
        return;
    memset(config, 0, sizeof *config);
    config->timeout_sec = JS_HTTP_DEFAULT_TIMEOUT;
}

void js_provider_config_free(js_provider_config *config)
{
    if (!config)
        return;
    free(config->theintrodb_key);
    free(config->introdb_key);
    free(config->skipdb_key);
    free(config->tmdb_key);
    free(config->priority_tv);
    free(config->priority_movie);
    free(config->priority_anime);
    memset(config, 0, sizeof *config);
}

/* ------------------------------------------------------------------ */
/* Provider list                                                       */
/* ------------------------------------------------------------------ */

static bool list_contains(const js_provider_list *list, const char *name)
{
    for (size_t idx = 0; idx < list->count; idx++) {
        if (strcmp(list->names[idx], name) == 0)
            return true;
    }
    return false;
}

static int list_append(js_provider_list *list, const char *name)
{
    char **grown = realloc(list->names, (list->count + 1) * sizeof *grown);
    if (!grown)
        return -1;
    list->names = grown;

    char *copy = js_strdup(name);
    if (!copy)
        return -1;
    list->names[list->count++] = copy;
    return 0;
}

void js_provider_list_free(js_provider_list *list)
{
    if (!list)
        return;
    for (size_t idx = 0; idx < list->count; idx++)
        free(list->names[idx]);
    free(list->names);
    list->names = NULL;
    list->count = 0;
}

static bool has_priority_text(const char *text)
{
    for (const char *cursor = text; *cursor; cursor++) {
        if (!isspace((unsigned char)*cursor) && *cursor != ',')
            return true;
    }
    return false;
}

static bool normalize_name(const char *source, char *destination, size_t size)
{
    size_t length = strlen(source);
    if (length == 0 || length >= size)
        return false;
    for (size_t idx = 0; idx < length; idx++)
        destination[idx] = (char)tolower((unsigned char)source[idx]);
    destination[length] = '\0';
    return true;
}

int js_provider_list_for_media(const js_provider_config *config,
                               const js_media *media, js_provider_list *out)
{
    if (!out)
        return -1;
    out->names = NULL;
    out->count = 0;
    if (!config || !media)
        return -1;

    bool anime = media->is_tv && media->mal > 0;
    const char *priority = NULL;
    if (anime)
        priority = config->priority_anime;
    else if (media->is_tv)
        priority = config->priority_tv;
    else
        priority = config->priority_movie;

    if (!priority || !has_priority_text(priority))
        priority = anime ? JS_DEFAULT_PRIORITY_ANIME : JS_DEFAULT_PRIORITY;

    char *work = js_strdup(priority);
    if (!work)
        return -1;

    char *save = NULL;
    for (char *token = strtok_r(work, ",", &save); token;
         token = strtok_r(NULL, ",", &save)) {
        char *trimmed = js_trim(token);
        char name[32];
        if (!normalize_name(trimmed, name, sizeof name))
            continue;
        if (!provider_known(name))
            continue;
        if (strcmp(name, "aniskip") == 0 && !(media->mal > 0 && media->episode > 0))
            continue;
        if (list_contains(out, name))
            continue;
        if (list_append(out, name) != 0) {
            free(work);
            js_provider_list_free(out);
            return -1;
        }
    }
    free(work);
    return 0;
}

/* ------------------------------------------------------------------ */
/* HTTP transport                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *data;
    size_t length;
    size_t capacity;
    bool   too_large;
} http_body;

static size_t http_body_write(char *data, size_t size, size_t count,
                              void *userdata)
{
    http_body *body = userdata;
    size_t chunk = size * count;
    if (chunk == 0)
        return 0;
    if (body->length + chunk > JS_HTTP_BODY_LIMIT) {
        body->too_large = true;
        return 0;
    }
    if (body->length + chunk + 1 > body->capacity) {
        size_t next = body->capacity ? body->capacity : 4096;
        while (next < body->length + chunk + 1)
            next *= 2;
        char *grown = realloc(body->data, next);
        if (!grown)
            return 0;
        body->data = grown;
        body->capacity = next;
    }
    memcpy(body->data + body->length, data, chunk);
    body->length += chunk;
    body->data[body->length] = '\0';
    return chunk;
}

static int curl_ready(void)
{
    static bool initialized;
    static bool failed;
    if (initialized)
        return 0;
    if (failed)
        return -1;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        failed = true;
        return -1;
    }
    initialized = true;
    return 0;
}

static int http_get(const char *url, const char *header, int timeout,
                    http_body *body, long *status, char *error,
                    size_t error_size)
{
    CURL *curl = curl_easy_init();
    if (!curl) {
        snprintf(error, error_size, "curl init failed");
        return -1;
    }

    struct curl_slist *headers = NULL;
    if (header && !(headers = curl_slist_append(headers, header))) {
        snprintf(error, error_size, "out of memory");
        curl_easy_cleanup(curl);
        return -1;
    }

    int connect_timeout = timeout < JS_HTTP_CONNECT_TIMEOUT ? timeout
                                                            : JS_HTTP_CONNECT_TIMEOUT;

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)timeout);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (long)connect_timeout);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "vlc-jumpskip/0.1");
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, http_body_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode code = curl_easy_perform(curl);
    if (code == CURLE_OK)
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);

    if (code != CURLE_OK) {
        if (body->too_large)
            snprintf(error, error_size, "response exceeds %lu bytes",
                     (unsigned long)JS_HTTP_BODY_LIMIT);
        else
            snprintf(error, error_size, "%s", curl_easy_strerror(code));
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return code == CURLE_OK ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* Request building                                                    */
/* ------------------------------------------------------------------ */

static bool media_has(const char *value)
{
    return value && *value;
}

static bool provider_ready(const char *provider, const js_media *media,
                           const char **reason)
{
    if (strcmp(provider, "introdb") == 0) {
        if (!media_has(media->imdb)) {
            *reason = "introdb requires an imdb id";
            return false;
        }
        return true;
    }
    if (strcmp(provider, "theintrodb") == 0) {
        if (!media_has(media->imdb) && media->tmdb <= 0 && media->tvdb <= 0) {
            *reason = "theintrodb requires an imdb, tmdb or tvdb id";
            return false;
        }
        return true;
    }
    if (strcmp(provider, "skipdb") == 0) {
        if (!media_has(media->imdb)) {
            *reason = "skipdb requires an imdb id";
            return false;
        }
        return true;
    }
    if (!(media->mal > 0 && media->episode > 0)) {
        *reason = "aniskip requires a mal id and an episode number";
        return false;
    }
    return true;
}

static long seconds_round(double value)
{
    return value > 0.0 ? (long)(value + 0.5) : 0;
}

static char *provider_url(const char *provider, const js_media *media)
{
    if (strcmp(provider, "introdb") == 0) {
        if (media->is_tv) {
            return js_asprintf("https://api.introdb.app/segments?imdb_id=%s"
                               "&season=%d&episode=%d",
                               media->imdb, media->season, media->episode);
        }
        return js_asprintf("https://api.introdb.app/segments?imdb_id=%s"
                           "&is_movie=true", media->imdb);
    }

    if (strcmp(provider, "theintrodb") == 0) {
        char *id;
        if (media_has(media->imdb))
            id = js_asprintf("imdb_id=%s", media->imdb);
        else if (media->tmdb > 0)
            id = js_asprintf("tmdb_id=%ld", media->tmdb);
        else
            id = js_asprintf("tvdb_id=%ld", media->tvdb);
        if (!id)
            return NULL;

        long duration_ms = media->duration > 0.0
                               ? (long)(media->duration * 1000.0 + 0.5)
                               : 0;
        char *url;
        if (media->is_tv) {
            url = js_asprintf("https://api.theintrodb.org/v4/media?%s"
                              "&season=%d&episode=%d&duration_ms=%ld",
                              id, media->season, media->episode, duration_ms);
        } else {
            url = js_asprintf("https://api.theintrodb.org/v4/media?%s"
                              "&duration_ms=%ld", id, duration_ms);
        }
        free(id);
        return url;
    }

    if (strcmp(provider, "skipdb") == 0) {
        char suffix[48];
        suffix[0] = '\0';
        if (media->duration > 0.0)
            snprintf(suffix, sizeof suffix, "&duration=%ld",
                     seconds_round(media->duration));
        if (media->is_tv) {
            return js_asprintf("https://api.skipdb.tv/api/segments?imdb_id=%s"
                               "&season=%d&episode=%d%s",
                               media->imdb, media->season, media->episode,
                               suffix);
        }
        return js_asprintf("https://api.skipdb.tv/api/segments?imdb_id=%s%s",
                           media->imdb, suffix);
    }

    return js_asprintf("https://api.aniskip.com/v2/skip-times/%ld/%d"
                       "?types=op&types=ed&types=recap&episodeLength=%ld",
                       media->mal, media->episode,
                       seconds_round(media->duration));
}

static char *provider_auth_header(const char *provider,
                                  const js_provider_config *config)
{
    const char *key = NULL;
    if (config) {
        if (strcmp(provider, "introdb") == 0)
            key = config->introdb_key;
        else if (strcmp(provider, "theintrodb") == 0)
            key = config->theintrodb_key;
        else if (strcmp(provider, "skipdb") == 0)
            key = config->skipdb_key;
    }
    if (!key || !*key)
        return NULL;
    if (strcmp(provider, "introdb") == 0)
        return js_asprintf("X-API-Key: %s", key);
    return js_asprintf("Authorization: Bearer %s", key);
}

/* ------------------------------------------------------------------ */
/* Query                                                               */
/* ------------------------------------------------------------------ */

int js_providers_query(const js_media *media, const char *provider,
                       const js_provider_config *config,
                       js_provider_result *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof *out);

    if (!provider_known(provider)) {
        snprintf(out->error, sizeof out->error, "unknown provider");
        return -1;
    }
    copy_name(out->name, sizeof out->name, provider);

    if (!media) {
        snprintf(out->error, sizeof out->error, "missing media identity");
        return -1;
    }

    const char *reason = NULL;
    if (!provider_ready(provider, media, &reason)) {
        snprintf(out->error, sizeof out->error, "%s", reason);
        return -1;
    }

    if (curl_ready() != 0) {
        snprintf(out->error, sizeof out->error, "curl init failed");
        return -1;
    }

    char *url = provider_url(provider, media);
    if (!url) {
        snprintf(out->error, sizeof out->error, "cannot build request url");
        return -1;
    }
    js_log(JS_LOG_DEBUG, "%s: GET %s", provider, url);

    char *header = provider_auth_header(provider, config);
    int timeout = config && config->timeout_sec > 0 ? config->timeout_sec
                                                    : JS_HTTP_DEFAULT_TIMEOUT;

    http_body body;
    memset(&body, 0, sizeof body);
    long status = 0;
    int rc = http_get(url, header, timeout, &body, &status, out->error,
                      sizeof out->error);

    free(url);
    free(header);

    if (rc != 0) {
        out->ok = false;
        free(body.data);
        return -1;
    }

    if (status == 404) {
        out->ok = true;
        free(body.data);
        return 0;
    }

    if (status >= 200 && status < 300) {
        int parsed = js_provider_parse_response(provider,
                                                body.data ? body.data : "",
                                                body.length, media->duration,
                                                out);
        free(body.data);
        if (parsed != 0) {
            out->ok = false;
            snprintf(out->error, sizeof out->error, "invalid JSON response");
            return -1;
        }
        return 0;
    }

    free(body.data);
    out->ok = false;
    snprintf(out->error, sizeof out->error, "HTTP %ld", status);
    return -1;
}
