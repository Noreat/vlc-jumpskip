#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "jumpskip/cache.h"
#include "jumpskip/media.h"
#include "jumpskip/segment.h"
#include "jumpskip/util.h"

static int g_failures;

#define ASSERT(cond)                                                            \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "ASSERT failed at %s:%d: %s\n", __FILE__, __LINE__, \
                    #cond);                                                     \
            return -1;                                                          \
        }                                                                       \
    } while (0)

static char *clone_string(const char *value)
{
    return value ? js_strdup(value) : NULL;
}

static void media_clone(js_media *dst, const js_media *src)
{
    js_media_init(dst);
    dst->title = clone_string(src->title);
    dst->imdb = clone_string(src->imdb);
    dst->year = src->year;
    dst->season = src->season;
    dst->episode = src->episode;
    dst->tmdb = src->tmdb;
    dst->tvdb = src->tvdb;
    dst->mal = src->mal;
    dst->is_tv = src->is_tv;
    dst->duration = src->duration;
}

static void media_set(js_media *media, const char *title, int year, int season,
                      int episode, int is_tv)
{
    js_media_init(media);
    media->title = clone_string(title);
    media->year = year;
    media->season = season;
    media->episode = episode;
    media->is_tv = is_tv != 0;
    media->duration = 1420.5;
}

/* Builds an entry whose media is a deep copy of media. Returns 0 on success. */
static int entry_from_media(js_entry *entry, const js_media *media, int64_t fetched_at,
                            int64_t expires_at)
{
    js_entry_init(entry);
    entry->key = js_media_key(media);
    if (!entry->key)
        return -1;
    media_clone(&entry->media, media);
    entry->fetched_at = fetched_at;
    entry->expires_at = expires_at;
    entry->segment_count = 2;
    entry->segments = calloc(entry->segment_count, sizeof(*entry->segments));
    if (!entry->segments) {
        js_entry_free(entry);
        return -1;
    }
    entry->segments[0].kind = JS_SEG_INTRO;
    entry->segments[0].start = 10.0;
    entry->segments[0].end = 40.0;
    snprintf(entry->segments[0].provider, sizeof(entry->segments[0].provider), "%s",
             "introdb");
    entry->segments[1].kind = JS_SEG_OUTRO;
    entry->segments[1].start = 1340.5;
    entry->segments[1].end = 1420.5;
    snprintf(entry->segments[1].provider, sizeof(entry->segments[1].provider), "%s",
             "skipdb");
    return 0;
}

static char *cache_file_path(const char *dir, const char *key)
{
    uint64_t hash = js_hash_fnv1a(key, strlen(key));
    char name[32];
    snprintf(name, sizeof(name), "e-%016llx.json", (unsigned long long)hash);
    return js_path_join(dir, name);
}

static int write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    size_t length = strlen(text);
    size_t written = fwrite(text, 1, length, file);
    int rc = fclose(file);
    return (written == length && rc == 0) ? 0 : -1;
}

static int test_store_and_lookup(const char *dir)
{
    js_cache *cache = js_cache_open(dir);
    ASSERT(cache != NULL);
    ASSERT(js_cache_dir(cache) != NULL);
    ASSERT(strcmp(js_cache_dir(cache), dir) == 0);

    js_media media;
    media_set(&media, "The Expanse", 2015, 1, 2, 1);
    int64_t now = js_now_sec();
    js_entry entry;
    ASSERT(entry_from_media(&entry, &media, now - 100, now + 3600) == 0);
    ASSERT(js_cache_store(cache, &entry) == 0);

    js_entry found;
    ASSERT(js_cache_lookup(cache, &media, now, &found) == 1);
    ASSERT(found.key != NULL);
    ASSERT(strcmp(found.key, entry.key) == 0);
    ASSERT(found.media.title != NULL);
    ASSERT(strcmp(found.media.title, "The Expanse") == 0);
    ASSERT(found.media.title != entry.media.title); /* deep copy, not aliased */
    ASSERT(found.media.season == 1);
    ASSERT(found.media.episode == 2);
    ASSERT(found.media.year == 2015);
    ASSERT(found.media.is_tv == true);
    ASSERT(found.media.duration > 1420.4 && found.media.duration < 1420.6);
    ASSERT(found.segment_count == 2);
    ASSERT(found.segments != NULL);
    ASSERT(found.segments[0].kind == JS_SEG_INTRO);
    ASSERT(found.segments[0].start > 9.999 && found.segments[0].start < 10.001);
    ASSERT(found.segments[0].end > 39.999 && found.segments[0].end < 40.001);
    ASSERT(strcmp(found.segments[0].provider, "introdb") == 0);
    ASSERT(found.segments[1].kind == JS_SEG_OUTRO);
    ASSERT(strcmp(found.segments[1].provider, "skipdb") == 0);
    ASSERT(found.fetched_at == now - 100);
    ASSERT(found.expires_at == now + 3600);
    js_entry_free(&found);

    /* A different media identity must miss. */
    js_media other;
    media_set(&other, "The Expanse", 2015, 1, 3, 1);
    js_entry miss;
    js_entry_init(&miss);
    ASSERT(js_cache_lookup(cache, &other, now, &miss) == 0);
    ASSERT(miss.key == NULL); /* out untouched */

    /* Stale entry: expiry in the past yields 2. */
    entry.expires_at = now - 10;
    ASSERT(js_cache_store(cache, &entry) == 0);
    js_entry stale;
    ASSERT(js_cache_lookup(cache, &media, now, &stale) == 2);
    ASSERT(stale.key != NULL && strcmp(stale.key, entry.key) == 0);
    js_entry_free(&stale);

    /* Corrupt file: garbage is ignored, not fatal. */
    char *path = cache_file_path(dir, entry.key);
    ASSERT(path != NULL);
    ASSERT(write_text(path, "{this is not json at all") == 0);
    js_entry corrupt;
    js_entry_init(&corrupt);
    ASSERT(js_cache_lookup(cache, &media, now, &corrupt) == 0);
    ASSERT(corrupt.key == NULL);
    free(path);

    /* Storing an entry without a key is rejected. */
    js_entry keyless;
    js_entry_init(&keyless);
    ASSERT(js_cache_store(cache, &keyless) == -1);
    js_entry_free(&keyless);

    js_entry_free(&entry);
    js_media_free(&media);
    js_media_free(&other);
    js_cache_close(cache);
    return 0;
}

static int test_count_prune_clear(const char *dir)
{
    js_cache *cache = js_cache_open(dir);
    ASSERT(cache != NULL);

    /* The corrupt file from the previous test is still on disk. */
    ASSERT(js_cache_count(cache) == 1);

    js_media second;
    media_set(&second, "Second Show", 2020, 2, 4, 1);
    int64_t now = js_now_sec();
    js_entry entry;
    ASSERT(entry_from_media(&entry, &second, now, now + 3600) == 0);
    ASSERT(js_cache_store(cache, &entry) == 0);
    js_entry_free(&entry);

    ASSERT(js_cache_count(cache) == 2);
    int removed = -1;
    ASSERT(js_cache_prune(cache, 1, 0, &removed) == 0);
    ASSERT(removed == 1);
    ASSERT(js_cache_count(cache) == 1);

    /* No age limit and no entry limit removes nothing. */
    removed = -1;
    ASSERT(js_cache_prune(cache, 0, 0, &removed) == 0);
    ASSERT(removed == 0);
    ASSERT(js_cache_count(cache) == 1);

    /* Age based pruning: backdate one file by three days. A third, distinct
     * entry guarantees the count grows no matter which file survived above. */
    js_media third;
    media_set(&third, "Third Show", 2021, 3, 5, 1);
    js_entry again;
    ASSERT(entry_from_media(&again, &third, now, now + 3600) == 0);
    ASSERT(js_cache_store(cache, &again) == 0);
    char *old_path = cache_file_path(dir, again.key);
    ASSERT(old_path != NULL);
    struct utimbuf old_times;
    old_times.actime = (time_t)(now - 3 * 86400);
    old_times.modtime = (time_t)(now - 3 * 86400);
    ASSERT(utime(old_path, &old_times) == 0);
    free(old_path);
    ASSERT(js_cache_count(cache) == 2);
    removed = -1;
    ASSERT(js_cache_prune(cache, 0, 1, &removed) == 0);
    ASSERT(removed == 1);
    ASSERT(js_cache_count(cache) == 1);
    js_entry_free(&again);
    js_media_free(&third);

    int cleared = js_cache_clear(cache);
    ASSERT(cleared == 1);
    ASSERT(js_cache_count(cache) == 0);
    ASSERT(js_cache_clear(cache) == 0);

    js_media_free(&second);
    js_cache_close(cache);
    return 0;
}

static int test_json_roundtrip(const char *dir)
{
    (void)dir;
    js_entry entry;
    js_entry_init(&entry);
    entry.key = js_strdup("title=show%20x&y=2020&s=0&e=0&tv=0");
    ASSERT(entry.key != NULL);
    entry.media.title = js_strdup("Show \"X\" & Y");
    ASSERT(entry.media.title != NULL);
    entry.media.year = 2020;
    entry.media.is_tv = false;
    entry.media.duration = 95.25;
    entry.fetched_at = 1797000000;
    entry.expires_at = 1799592000;
    entry.segment_count = 1;
    entry.segments = calloc(1, sizeof(*entry.segments));
    ASSERT(entry.segments != NULL);
    entry.segments[0].kind = JS_SEG_RECAP;
    entry.segments[0].start = 0.0;
    entry.segments[0].end = 12.345;
    snprintf(entry.segments[0].provider, sizeof(entry.segments[0].provider), "%s", "chapters");

    char *json = js_entry_to_json(&entry);
    ASSERT(json != NULL);
    ASSERT(strstr(json, "\"schema\":\"vlc-jumpskip/1\"") != NULL);
    ASSERT(strstr(json, "Show \\\"X\\\" & Y") != NULL);

    js_entry parsed;
    ASSERT(js_entry_from_json(json, strlen(json), &parsed) == 0);
    ASSERT(parsed.key != NULL && strcmp(parsed.key, entry.key) == 0);
    ASSERT(parsed.media.title != NULL);
    ASSERT(strcmp(parsed.media.title, "Show \"X\" & Y") == 0);
    ASSERT(parsed.media.year == 2020);
    ASSERT(parsed.media.is_tv == false);
    ASSERT(parsed.media.duration > 95.24 && parsed.media.duration < 95.26);
    ASSERT(parsed.segment_count == 1);
    ASSERT(parsed.segments[0].kind == JS_SEG_RECAP);
    ASSERT(parsed.segments[0].end > 12.344 && parsed.segments[0].end < 12.346);
    ASSERT(strcmp(parsed.segments[0].provider, "chapters") == 0);
    ASSERT(parsed.fetched_at == 1797000000);
    ASSERT(parsed.expires_at == 1799592000);
    js_entry_free(&parsed);

    /* Re-serializing must reproduce identical bytes. */
    char *again = js_entry_to_json(&entry);
    ASSERT(again != NULL);
    ASSERT(strcmp(again, json) == 0);
    free(again);

    /* Minimal entry: optional numbers default to 0, unknown fields are ignored. */
    const char *minimal =
        "{\"schema\":\"vlc-jumpskip/1\",\"key\":\"k\",\"unknown\":{\"a\":[1,2,3]},"
        "\"media\":{\"title\":null,\"tmdb\":42},\"segments\":[]}";
    js_entry small;
    ASSERT(js_entry_from_json(minimal, strlen(minimal), &small) == 0);
    ASSERT(small.key != NULL && strcmp(small.key, "k") == 0);
    ASSERT(small.media.title == NULL);
    ASSERT(small.media.tmdb == 42);
    ASSERT(small.media.year == 0);
    ASSERT(small.segment_count == 0);
    ASSERT(small.fetched_at == 0 && small.expires_at == 0);
    js_entry_free(&small);

    /* Malformed input is rejected. */
    js_entry bad;
    ASSERT(js_entry_from_json(json, strlen(json) - 1, &bad) == -1);
    ASSERT(js_entry_from_json("{\"schema\":\"wrong\"}", 18, &bad) == -1);
    ASSERT(js_entry_from_json("[]", 2, &bad) == -1);
    ASSERT(js_entry_from_json("", 0, &bad) == -1);
    const char *schema_only = "{\"schema\":\"vlc-jumpskip/1\"}";
    ASSERT(js_entry_from_json(schema_only, strlen(schema_only), &bad) == -1);
    const char *no_kind =
        "{\"schema\":\"vlc-jumpskip/1\",\"key\":\"k\",\"media\":{},"
        "\"segments\":[{\"start\":1}]}";
    ASSERT(js_entry_from_json(no_kind, strlen(no_kind), &bad) == -1);
    const char *bad_kind =
        "{\"schema\":\"vlc-jumpskip/1\",\"key\":\"k\",\"media\":{},"
        "\"segments\":[{\"kind\":\"nope\"}]}";
    ASSERT(js_entry_from_json(bad_kind, strlen(bad_kind), &bad) == -1);

    free(json);
    js_entry_free(&entry);
    return 0;
}

static int cleanup_dir(const char *dir)
{
    DIR *handle = opendir(dir);
    if (handle) {
        struct dirent *de = NULL;
        while ((de = readdir(handle)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
                continue;
            char *path = js_path_join(dir, de->d_name);
            if (path) {
                unlink(path);
                free(path);
            }
        }
        closedir(handle);
    }
    return rmdir(dir);
}

int main(void)
{
    char template[] = "/tmp/jumpskip-cache-XXXXXX";
    char *dir = mkdtemp(template);
    if (!dir) {
        perror("mkdtemp");
        return 1;
    }

    struct {
        const char *name;
        int (*fn)(const char *);
    } tests[] = {
        {"store_and_lookup", test_store_and_lookup},
        {"count_prune_clear", test_count_prune_clear},
        {"json_roundtrip", test_json_roundtrip},
    };

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int rc = tests[i].fn(dir);
        if (rc != 0) {
            fprintf(stderr, "FAIL %s\n", tests[i].name);
            g_failures++;
        } else {
            printf("ok   %s\n", tests[i].name);
        }
    }

    if (cleanup_dir(dir) != 0) {
        fprintf(stderr, "FAIL cleanup: cannot remove %s\n", dir);
        g_failures++;
    }

    if (g_failures != 0) {
        fprintf(stderr, "%d test(s) failed\n", g_failures);
        return 1;
    }
    printf("all cache tests passed\n");
    return 0;
}
