#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "jumpskip/cache.h"
#include "jumpskip/config.h"
#include "jumpskip/media.h"
#include "jumpskip/providers.h"
#include "jumpskip/resolve.h"
#include "jumpskip/segment.h"
#include "jumpskip/util.h"
#include "jumpskip/version.h"

typedef struct {
    bool force;
    bool offline;
    bool json;
    bool no_resolve;
    const char *title;
    int year;
    int season;
    int episode;
    const char *imdb;
    double duration;
} fetch_options;

static void usage(FILE *out)
{
    fprintf(out,
        "usage: jumpskipctl [options] <command> [args]\n"
        "\n"
        "options:\n"
        "  --config PATH       config file (default: ~/.config/vlc-jumpskip/config.ini)\n"
        "  --cache-dir DIR     override the cache directory\n"
        "  -v, --verbose       debug logging\n"
        "  -q, --quiet         only errors\n"
        "  --version           print the version\n"
        "  --no-resolve        never resolve titles to IMDb/TMDb ids\n"
        "\n"
        "commands:\n"
        "  fetch [options] PATH...   resolve and cache segment timestamps\n"
        "  playlist [options] PATH|M3U\n"
        "                            fetch every entry of a playlist\n"
        "  show [--json] PATH        print cached segments\n"
        "  submit [options] PATH     report a segment to the providers\n"
        "  stats                     cache statistics\n"
        "  prune                     apply max_entries / max_age_days\n"
        "  clear                     delete all cached entries\n"
        "  cache-dir                 print the cache directory\n"
        "  config-path               print the config file path\n"
        "\n"
        "fetch options:\n"
        "  --force             ignore a fresh cache entry\n"
        "  --offline           never contact providers (cache only)\n"
        "  --title TITLE       override the parsed title\n"
        "  --year YEAR         override the release year\n"
        "  --season N          override the season\n"
        "  --episode N         override the episode\n"
        "  --imdb ID           override the IMDb id (tt...)\n"
        "  --duration SECONDS  runtime, used for end-anchored segments\n"
        "\n"
        "submit options:\n"
        "  --type KIND         intro, recap, outro, preview or post_credits\n"
        "  --start SECONDS     segment start\n"
        "  --end SECONDS       segment end\n"
        "  --provider NAME     only report to this provider (repeatable)\n"
        "  --yes               actually send; without it the request is a dry run\n");
}

static void fatal(const char *message)
{
    fprintf(stderr, "jumpskipctl: %s\n", message);
    exit(1);
}

static void *xrealloc(void *pointer, size_t size)
{
    void *result = realloc(pointer, size);
    if (!result)
        fatal("out of memory");
    return result;
}

static char *xstrdup_local(const char *value)
{
    char *copy = js_strdup(value);
    if (!copy)
        fatal("out of memory");
    return copy;
}

static void media_copy(js_media *dst, const js_media *src)
{
    js_media_init(dst);
    dst->title = src->title ? xstrdup_local(src->title) : NULL;
    dst->imdb = src->imdb ? xstrdup_local(src->imdb) : NULL;
    dst->year = src->year;
    dst->season = src->season;
    dst->episode = src->episode;
    dst->tmdb = src->tmdb;
    dst->tvdb = src->tvdb;
    dst->mal = src->mal;
    dst->is_tv = src->is_tv;
    dst->duration = src->duration;
}

static int64_t entry_expiry(int days)
{
    if (days <= 0)
        return INT64_MAX;
    return js_now_sec() + (int64_t)days * 86400;
}

static char *media_label(const js_media *media)
{
    const char *title = media->title ? media->title : (media->imdb ? media->imdb : "?");
    if (media->is_tv && media->season > 0 && media->episode > 0)
        return js_asprintf("%s S%02dE%02d", title, media->season, media->episode);
    if (media->year > 0)
        return js_asprintf("%s (%d)", title, media->year);
    return js_asprintf("%s", title);
}

static double parse_double(const char *value, double fallback)
{
    if (!value || !*value)
        return fallback;
    char *end = NULL;
    errno = 0;
    double parsed = strtod(value, &end);
    if (errno != 0 || end == value || *end != '\0' || parsed < 0)
        return fallback;
    return parsed;
}

static int parse_number(const char *value, int fallback)
{
    if (!value || !*value)
        return fallback;
    char *end = NULL;
    errno = 0;
    long parsed = strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < 0 || parsed > 100000)
        return fallback;
    return (int)parsed;
}

static int build_media(const char *path, const fetch_options *options, js_media *out)
{
    js_media_init(out);
    int rc = js_identify_path(path, options->title, out);
    if (rc != 0 && !options->title && !options->imdb)
        return -1;
    if (options->title) {
        free(out->title);
        out->title = xstrdup_local(options->title);
    }
    if (options->imdb) {
        free(out->imdb);
        out->imdb = xstrdup_local(options->imdb);
    }
    if (options->year > 0)
        out->year = options->year;
    if (options->season > 0) {
        out->season = options->season;
        out->is_tv = true;
    }
    if (options->episode > 0) {
        out->episode = options->episode;
        out->is_tv = true;
    }
    if (options->duration > 0)
        out->duration = options->duration;
    return 0;
}

static void append_segments(js_segment **target, size_t *count, const js_segment *source, size_t source_count)
{
    if (source_count == 0)
        return;
    *target = xrealloc(*target, (*count + source_count) * sizeof(**target));
    memcpy(*target + *count, source, source_count * sizeof(**target));
    *count += source_count;
}

static int query_providers(const js_config *config, const js_media *media,
                           js_segment **segments, size_t *segment_count, int *provider_count)
{
    js_provider_list list;
    if (js_provider_list_for_media(&config->providers, media, &list) != 0)
        return -1;

    int succeeded = 0;
    int failed = 0;
    for (size_t i = 0; i < list.count; i++) {
        js_provider_result result;
        memset(&result, 0, sizeof(result));
        int rc = js_providers_query(media, list.names[i], &config->providers, &result);
        if (rc != 0) {
            js_log(JS_LOG_WARN, "%s: %s", list.names[i], result.error);
            free(result.segments);
            failed++;
            continue;
        }
        succeeded++;
        if (result.segment_count > 0) {
            js_log(JS_LOG_INFO, "%s: %zu segment(s)", list.names[i], result.segment_count);
            append_segments(segments, segment_count, result.segments, result.segment_count);
        } else {
            js_log(JS_LOG_DEBUG, "%s: no segments", list.names[i]);
        }
        free(result.segments);
    }
    js_provider_list_free(&list);

    if (provider_count)
        *provider_count = succeeded;
    if (succeeded == 0 && failed > 0)
        return -1;
    js_segments_sort(*segments, *segment_count);
    return 0;
}

static int resolve_media(const js_config *config, js_media *media)
{
    js_resolve_config resolver;
    js_resolve_config_init(&resolver);
    resolver.tmdb_key = config->providers.tmdb_key;
    resolver.timeout_sec = config->providers.timeout_sec;
    return js_resolve_media(media, &resolver);
}

static int fetch_one(js_cache *cache, const js_config *config, const char *path,
                     const fetch_options *options)
{
    js_media media;
    if (build_media(path, options, &media) != 0) {
        js_log(JS_LOG_ERROR, "cannot identify media: %s", path);
        return -1;
    }
    if (!options->offline && !options->no_resolve && !media.imdb) {
        if (resolve_media(config, &media) != 0)
            js_log(JS_LOG_WARN, "%s: could not resolve an IMDb id, continuing with title only", path);
    }
    char *key = js_media_key(&media);
    if (!key) {
        js_log(JS_LOG_ERROR, "no stable identity for %s", path);
        js_media_free(&media);
        return -1;
    }

    js_entry existing;
    js_entry_init(&existing);
    int lookup = js_cache_lookup(cache, &media, js_now_sec(), &existing);
    if (lookup == 1 && !options->force) {
        js_log(JS_LOG_INFO, "%s: cached (%zu segment(s))", key, existing.segment_count);
        js_entry_free(&existing);
        free(key);
        js_media_free(&media);
        return 0;
    }
    js_entry_free(&existing);

    if (options->offline) {
        js_log(JS_LOG_ERROR, "%s: not in cache (offline)", key);
        free(key);
        js_media_free(&media);
        return -1;
    }

    js_segment *segments = NULL;
    size_t segment_count = 0;
    int provider_count = 0;
    if (query_providers(config, &media, &segments, &segment_count, &provider_count) != 0) {
        printf("%s\t0\tprovider error\n", key);
        free(segments);
        free(key);
        js_media_free(&media);
        return -1;
    }

    js_entry entry;
    js_entry_init(&entry);
    entry.key = key;
    media_copy(&entry.media, &media);
    entry.segments = segments;
    entry.segment_count = segment_count;
    entry.fetched_at = js_now_sec();
    entry.expires_at = entry_expiry(segment_count > 0 ? config->ttl_days : config->empty_ttl_days);
    if (js_cache_store(cache, &entry) != 0) {
        js_log(JS_LOG_ERROR, "%s: could not write cache", key);
        js_entry_free(&entry);
        js_media_free(&media);
        return -1;
    }

    char *label = media_label(&media);
    printf("%s\t%zu\t%d provider(s)\n", label, entry.segment_count, provider_count);
    free(label);
    js_entry_free(&entry);
    js_media_free(&media);
    return 0;
}

static int read_playlist(const char *path, char ***paths, size_t *count)
{
    FILE *handle = fopen(path, "r");
    if (!handle) {
        js_log(JS_LOG_ERROR, "cannot read playlist %s: %s", path, strerror(errno));
        return -1;
    }
    char line[4096];
    while (fgets(line, sizeof(line), handle)) {
        char *text = js_trim(line);
        if (*text == '\0' || *text == '#' || *text == ';')
            continue;
        char *expanded = (text[0] == '~') ? js_expand_home(text) : js_strdup(text);
        if (!expanded)
            continue;
        *paths = xrealloc(*paths, (*count + 1) * sizeof(**paths));
        (*paths)[(*count)++] = expanded;
    }
    fclose(handle);
    return 0;
}

static bool looks_like_playlist(const char *path)
{
    size_t length = strlen(path);
    if ((length > 4 && js_str_ieq(path + length - 4, ".m3u")) ||
        (length > 5 && js_str_ieq(path + length - 5, ".m3u8")))
        return true;
    FILE *handle = fopen(path, "r");
    if (!handle)
        return false;
    char line[64];
    bool playlist = false;
    if (fgets(line, sizeof line, handle)) {
        char *text = js_trim(line);
        playlist = strncmp(text, "#EXTM3U", 7) == 0;
    }
    fclose(handle);
    return playlist;
}

static int command_fetch(int argc, char **argv, js_cache *cache, const js_config *config,
                         fetch_options options, bool force_playlist)
{
    int errors = 0;
    bool any = false;
    for (int i = 0; i < argc; i++) {
        if (force_playlist || looks_like_playlist(argv[i])) {
            char **paths = NULL;
            size_t count = 0;
            if (read_playlist(argv[i], &paths, &count) == 0) {
                for (size_t j = 0; j < count; j++) {
                    any = true;
                    if (fetch_one(cache, config, paths[j], &options) != 0)
                        errors++;
                    free(paths[j]);
                }
                free(paths);
            } else {
                errors++;
            }
            continue;
        }
        any = true;
        if (fetch_one(cache, config, argv[i], &options) != 0)
            errors++;
    }
    if (!any) {
        usage(stderr);
        return 1;
    }
    return errors == 0 ? 0 : 1;
}

static int command_show(int argc, char **argv, js_cache *cache, const js_config *config,
                        const fetch_options *options)
{
    if (argc != 1) {
        usage(stderr);
        return 1;
    }
    js_media media;
    if (build_media(argv[0], options, &media) != 0) {
        js_log(JS_LOG_ERROR, "cannot identify media: %s", argv[0]);
        return 1;
    }
    if (!options->no_resolve && !options->offline && !media.imdb)
        resolve_media(config, &media);
    js_entry entry;
    js_entry_init(&entry);
    int lookup = js_cache_lookup(cache, &media, js_now_sec(), &entry);
    js_media_free(&media);
    if (lookup == 0) {
        js_log(JS_LOG_ERROR, "not cached");
        js_entry_free(&entry);
        return 1;
    }
    if (options->json) {
        char *json = js_entry_to_json(&entry);
        if (json) {
            puts(json);
            free(json);
        }
    } else {
        printf("%s\t%s\t%.3f\t%.3f\n", "kind", "provider", 0.0, 0.0);
        for (size_t i = 0; i < entry.segment_count; i++) {
            printf("%s\t%s\t%.3f\t%.3f\n",
                js_segment_kind_name(entry.segments[i].kind),
                entry.segments[i].provider,
                entry.segments[i].start, entry.segments[i].end);
        }
        if (lookup == 2)
            fprintf(stderr, "jumpskipctl: note: entry is stale\n");
    }
    js_entry_free(&entry);
    return 0;
}


static int merge_submitted_segment(js_cache *cache, const js_config *config,
                                   const js_media *media, js_segment_kind kind,
                                   double start, double end, const char *provider_name)
{
    js_entry entry;
    js_entry_init(&entry);
    int lookup = js_cache_lookup(cache, media, js_now_sec(), &entry);
    if (lookup == 0) {
        entry.key = js_media_key(media);
        if (!entry.key) {
            js_entry_free(&entry);
            return -1;
        }
        media_copy(&entry.media, media);
        entry.fetched_at = js_now_sec();
        entry.expires_at = entry_expiry(config->ttl_days);
    }

    bool duplicate = false;
    for (size_t i = 0; i < entry.segment_count; i++) {
        const js_segment *segment = &entry.segments[i];
        if (segment->kind == kind && fabs(segment->start - start) < 0.5 &&
            fabs(segment->end - end) < 0.5) {
            duplicate = true;
            break;
        }
    }
    if (!duplicate) {
        js_segment *grown = realloc(entry.segments,
                                    (entry.segment_count + 1) * sizeof(*entry.segments));
        if (!grown) {
            js_entry_free(&entry);
            return -1;
        }
        entry.segments = grown;
        js_segment *segment = &entry.segments[entry.segment_count++];
        memset(segment, 0, sizeof(*segment));
        segment->kind = kind;
        segment->start = start;
        segment->end = end;
        snprintf(segment->provider, sizeof(segment->provider), "%s", provider_name);
        js_segments_sort(entry.segments, entry.segment_count);
    }
    entry.expires_at = entry_expiry(entry.segment_count > 0 ? config->ttl_days
                                                            : config->empty_ttl_days);
    int rc = js_cache_store(cache, &entry);
    js_entry_free(&entry);
    return rc;
}

static int command_submit(int argc, char **argv, js_cache *cache, const js_config *config,
                          fetch_options options, js_segment_kind kind, double start,
                          double end, char **providers, size_t provider_count, bool yes)
{
    if (argc != 1) {
        fprintf(stderr, "jumpskipctl: submit needs exactly one file\n");
        return 1;
    }
    if (!(end > start)) {
        fprintf(stderr, "jumpskipctl: --end must be greater than --start\n");
        return 1;
    }
    if (end - start < 3.0) {
        fprintf(stderr, "jumpskipctl: segment is shorter than 3 seconds\n");
        return 1;
    }

    js_media media;
    if (build_media(argv[0], &options, &media) != 0) {
        js_log(JS_LOG_ERROR, "cannot identify media: %s", argv[0]);
        return 1;
    }
    if (media.duration <= 0 && options.duration > 0)
        media.duration = options.duration;
    if (!options.no_resolve && !media.imdb) {
        if (resolve_media(config, &media) != 0)
            js_log(JS_LOG_WARN, "could not resolve an IMDb id, submitting with title only");
    }

    js_provider_list configured;
    if (js_provider_list_for_media(&config->providers, &media, &configured) != 0) {
        js_media_free(&media);
        return 1;
    }

    int accepted = 0, attempted = 0, planned = 0;

    for (size_t i = 0; i < configured.count; i++) {
        const char *name = configured.names[i];
        if (provider_count > 0) {
            bool wanted = false;
            for (size_t p = 0; p < provider_count; p++)
                if (strcmp(providers[p], name) == 0)
                    wanted = true;
            if (!wanted)
                continue;
        }
        if (!js_provider_supports_submission(name, kind)) {
            js_log(JS_LOG_DEBUG, "%s: segment type not supported", name);
            continue;
        }
        char *payload = NULL;
        if (js_provider_submission_payload(name, &media, kind, start, end,
                                           media.duration, &payload) != 0) {
            fprintf(stderr, "%s\tskipped\tmissing media data\n", name);
            continue;
        }
        if (!yes) {
            planned++;
            printf("%s\tdry-run\t%s\n", name, payload);
            free(payload);
            continue;
        }
        free(payload);
        js_submit_result result;
        attempted++;
        if (js_providers_submit(&media, kind, start, end, &config->providers, name,
                                &result) == 0) {
            accepted++;
            printf("%s\tok\t%s\n", name, result.message);
            if (merge_submitted_segment(cache, config, &media, kind, start, end, name) != 0)
                js_log(JS_LOG_WARN, "could not merge submitted segment into cache");
        } else {
            printf("%s\tfailed\t%s\n", name, result.message);
        }
    }
    js_provider_list_free(&configured);

    if (!yes) {
        if (planned == 0)
            fprintf(stderr, "jumpskipctl: no provider with API key supports this segment\n");
        else
            fprintf(stderr, "jumpskipctl: dry run, add --yes to submit\n");
        js_media_free(&media);
        return planned > 0 ? 0 : 1;
    }
    js_media_free(&media);
    if (attempted == 0) {
        fprintf(stderr, "jumpskipctl: no provider attempted (API key missing or type unsupported)\n");
        return 1;
    }
    return accepted > 0 ? 0 : 1;
}

static int command_stats(js_cache *cache)
{
    int count = js_cache_count(cache);
    if (count < 0) {
        js_log(JS_LOG_ERROR, "cannot read cache directory");
        return 1;
    }
    printf("dir\t%s\n", js_cache_dir(cache));
    printf("entries\t%d\n", count);
    return 0;
}

int main(int argc, char **argv)
{
    js_config config;
    js_config_init(&config);
    char *config_path = js_config_default_path();
    const char *cache_dir_override = NULL;
    bool no_resolve = false;
    int log_level = JS_LOG_INFO;

    int index = 1;
    for (; index < argc; index++) {
        const char *arg = argv[index];
        if (strcmp(arg, "--config") == 0 && index + 1 < argc) {
            free(config_path);
            config_path = xstrdup_local(argv[++index]);
        } else if (strcmp(arg, "--cache-dir") == 0 && index + 1 < argc) {
            cache_dir_override = argv[++index];
        } else if (strcmp(arg, "--no-resolve") == 0) {
            no_resolve = true;
        } else if (strcmp(arg, "-v") == 0 || strcmp(arg, "--verbose") == 0) {
            log_level = JS_LOG_DEBUG;
        } else if (strcmp(arg, "-q") == 0 || strcmp(arg, "--quiet") == 0) {
            log_level = JS_LOG_ERROR;
        } else if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            usage(stdout);
            free(config_path);
            js_config_free(&config);
            return 0;
        } else if (strcmp(arg, "--version") == 0) {
            printf("jumpskipctl %s\n", JUMPSKIP_VERSION);
            free(config_path);
            js_config_free(&config);
            return 0;
        } else if (arg[0] == '-') {
            fprintf(stderr, "jumpskipctl: unknown option %s\n", arg);
            usage(stderr);
            free(config_path);
            js_config_free(&config);
            return 1;
        } else {
            break;
        }
    }
    js_log_set_level(log_level);

    if (index >= argc) {
        usage(stderr);
        free(config_path);
        js_config_free(&config);
        return 1;
    }

    if (js_config_load(&config, config_path) != 0) {
        free(config_path);
        js_config_free(&config);
        return 1;
    }

    char *cache_dir = NULL;
    if (cache_dir_override) {
        cache_dir = js_strdup(cache_dir_override);
    } else if (config.cache_dir && *config.cache_dir) {
        cache_dir = (config.cache_dir[0] == '~') ? js_expand_home(config.cache_dir)
                                               : js_strdup(config.cache_dir);
    } else {
        cache_dir = js_default_cache_dir();
    }
    if (!cache_dir)
        fatal("cannot determine cache directory");

    js_cache *cache = js_cache_open(cache_dir);
    free(cache_dir);
    if (!cache) {
        js_log(JS_LOG_ERROR, "cannot open cache directory");
        free(config_path);
        js_config_free(&config);
        return 1;
    }

    const char *command = argv[index++];
    int result = 1;

    if (strcmp(command, "cache-dir") == 0) {
        printf("%s\n", js_cache_dir(cache));
        result = 0;
    } else if (strcmp(command, "config-path") == 0) {
        printf("%s\n", config_path);
        result = 0;
    } else if (strcmp(command, "stats") == 0) {
        result = command_stats(cache);
    } else if (strcmp(command, "prune") == 0) {
        int removed = 0;
        result = js_cache_prune(cache, config.max_entries, config.max_age_days, &removed) == 0 ? 0 : 1;
        printf("removed\t%d\n", removed);
    } else if (strcmp(command, "clear") == 0) {
        int removed = js_cache_clear(cache);
        result = removed < 0 ? 1 : 0;
        printf("removed\t%d\n", removed);
    } else if (strcmp(command, "fetch") == 0 || strcmp(command, "playlist") == 0) {
        fetch_options options;
        memset(&options, 0, sizeof(options));
        options.no_resolve = no_resolve;
        char **paths = calloc((size_t)(argc > 0 ? argc : 1), sizeof(*paths));
        if (!paths) {
            js_log(JS_LOG_ERROR, "out of memory");
            js_cache_close(cache);
            free(config_path);
            js_config_free(&config);
            return 1;
        }
        size_t path_count = 0;
        for (int arg_index = index; arg_index < argc; arg_index++) {
            const char *arg = argv[arg_index];
            if (!strcmp(arg, "--force")) {
                options.force = true;
            } else if (!strcmp(arg, "--no-resolve")) {
                options.no_resolve = true;
            } else if (!strcmp(arg, "--offline")) {
                options.offline = true;
            } else if (!strcmp(arg, "--json")) {
                options.json = true;
            } else if (!strcmp(arg, "--title") && arg_index + 1 < argc) {
                options.title = argv[++arg_index];
            } else if (!strcmp(arg, "--year") && arg_index + 1 < argc) {
                options.year = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--season") && arg_index + 1 < argc) {
                options.season = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--episode") && arg_index + 1 < argc) {
                options.episode = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--imdb") && arg_index + 1 < argc) {
                options.imdb = argv[++arg_index];
            } else if (!strcmp(arg, "--duration") && arg_index + 1 < argc) {
                options.duration = parse_double(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--m3u") && arg_index + 1 < argc) {
                arg_index++;
            } else if (arg[0] == '-') {
                fprintf(stderr, "jumpskipctl: unknown option %s\n", arg);
                break;
            } else {
                paths[path_count++] = (char *)arg;
            }
        }
        result = command_fetch((int)path_count, paths, cache, &config, options,
                               strcmp(command, "playlist") == 0);
        free(paths);
    } else if (strcmp(command, "submit") == 0) {
        fetch_options options;
        memset(&options, 0, sizeof(options));
        options.no_resolve = no_resolve;
        js_segment_kind kind = JS_SEG_INTRO;
        double start = -1.0, end = -1.0;
        char *providers[8];
        size_t provider_count = 0;
        bool yes = false;
        bool have_kind = false;
        const char *path = NULL;
        for (int arg_index = index; arg_index < argc; arg_index++) {
            const char *arg = argv[arg_index];
            if (!strcmp(arg, "--yes")) {
                yes = true;
            } else if (!strcmp(arg, "--no-resolve")) {
                options.no_resolve = true;
            } else if (!strcmp(arg, "--type") && arg_index + 1 < argc) {
                const char *name = argv[++arg_index];
                if (!js_segment_kind_parse(name, &kind)) {
                    fprintf(stderr, "jumpskipctl: unknown segment type %s\n", name);
                    break;
                }
                have_kind = true;
            } else if (!strcmp(arg, "--start") && arg_index + 1 < argc) {
                start = parse_double(argv[++arg_index], -1.0);
            } else if (!strcmp(arg, "--end") && arg_index + 1 < argc) {
                end = parse_double(argv[++arg_index], -1.0);
            } else if (!strcmp(arg, "--duration") && arg_index + 1 < argc) {
                options.duration = parse_double(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--title") && arg_index + 1 < argc) {
                options.title = argv[++arg_index];
            } else if (!strcmp(arg, "--year") && arg_index + 1 < argc) {
                options.year = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--season") && arg_index + 1 < argc) {
                options.season = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--episode") && arg_index + 1 < argc) {
                options.episode = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--imdb") && arg_index + 1 < argc) {
                options.imdb = argv[++arg_index];
            } else if (!strcmp(arg, "--provider") && arg_index + 1 < argc) {
                if (provider_count < sizeof(providers) / sizeof(providers[0]))
                    providers[provider_count++] = argv[++arg_index];
            } else if (arg[0] == '-') {
                fprintf(stderr, "jumpskipctl: unknown option %s\n", arg);
                path = NULL;
                break;
            } else if (!path) {
                path = arg;
            } else {
                fprintf(stderr, "jumpskipctl: submit accepts one file\n");
                path = NULL;
                break;
            }
        }
        if (!have_kind || start < 0 || end < 0) {
            fprintf(stderr, "jumpskipctl: --type, --start and --end are required\n");
            result = 1;
        } else if (!path) {
            fprintf(stderr, "jumpskipctl: submit needs a file\n");
            result = 1;
        } else {
            result = command_submit(1, (char **)&path, cache, &config,
                                    options, kind, start, end, providers, provider_count, yes);
        }
    } else if (strcmp(command, "show") == 0) {
        fetch_options options;
        memset(&options, 0, sizeof(options));
        options.no_resolve = no_resolve;
        const char *path = NULL;
        for (int arg_index = index; arg_index < argc; arg_index++) {
            const char *arg = argv[arg_index];
            if (!strcmp(arg, "--json")) {
                options.json = true;
            } else if (!strcmp(arg, "--offline")) {
                options.offline = true;
            } else if (!strcmp(arg, "--no-resolve")) {
                options.no_resolve = true;
            } else if (!strcmp(arg, "--title") && arg_index + 1 < argc) {
                options.title = argv[++arg_index];
            } else if (!strcmp(arg, "--year") && arg_index + 1 < argc) {
                options.year = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--season") && arg_index + 1 < argc) {
                options.season = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--episode") && arg_index + 1 < argc) {
                options.episode = parse_number(argv[++arg_index], 0);
            } else if (!strcmp(arg, "--imdb") && arg_index + 1 < argc) {
                options.imdb = argv[++arg_index];
            } else if (!strcmp(arg, "--duration") && arg_index + 1 < argc) {
                options.duration = parse_double(argv[++arg_index], 0);
            } else if (arg[0] == '-') {
                fprintf(stderr, "jumpskipctl: unknown option %s\n", arg);
                path = NULL;
                break;
            } else if (!path) {
                path = arg;
            }
        }
        if (!path) {
            usage(stderr);
            result = 1;
        } else {
            result = command_show(1, (char **)&path, cache, &config, &options);
        }
    } else {
        fprintf(stderr, "jumpskipctl: unknown command %s\n", command);
        usage(stderr);
        result = 1;
    }

    js_cache_close(cache);
    free(config_path);
    js_config_free(&config);
    return result;
}
