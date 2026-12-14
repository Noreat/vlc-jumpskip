/*
 * Tests for the provider layer. No network access: response parsing, provider
 * selection and configuration are exercised against inline fixtures.
 */

#include "jumpskip/providers.h"
#include "jumpskip/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define ASSERT(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

#define ASSERT_INT(actual, expected)                                       \
    do {                                                                     \
        long long check_actual_ = (long long)(actual);                       \
        long long check_expected_ = (long long)(expected);                   \
        g_checks++;                                                          \
        if (check_actual_ != check_expected_) {                              \
            g_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %lld\n",       \
                    __FILE__, __LINE__, #actual, check_actual_,              \
                    check_expected_);                                        \
        }                                                                    \
    } while (0)

static double abs_diff(double left, double right)
{
    return left > right ? left - right : right - left;
}

static void check_close(const char *label, double actual, double expected)
{
    g_checks++;
    if (abs_diff(actual, expected) > 1e-6) {
        g_failures++;
        fprintf(stderr, "FAIL %s: %.6f != %.6f\n", label, actual, expected);
    }
}

static void result_free(js_provider_result *result)
{
    free(result->segments);
    result->segments = NULL;
    result->segment_count = 0;
}

static int parse_fixture(const char *label, const char *provider,
                         const char *json, double duration,
                         js_provider_result *out)
{
    memset(out, 0, sizeof *out);
    int rc = js_provider_parse_response(provider, json, strlen(json), duration,
                                        out);

    g_checks++;
    if (rc != 0) {
        g_failures++;
        fprintf(stderr, "FAIL %s: parse returned %d (%s)\n", label, rc,
                out->error);
        return -1;
    }
    g_checks++;
    if (!out->ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s: ok is false (%s)\n", label, out->error);
    }
    g_checks++;
    if (strcmp(out->name, provider) != 0) {
        g_failures++;
        fprintf(stderr, "FAIL %s: name is '%s', expected '%s'\n", label,
                out->name, provider);
    }
    return 0;
}

static void expect_count(const char *label, const js_provider_result *result,
                         size_t expected)
{
    g_checks++;
    if (result->segment_count != expected) {
        g_failures++;
        fprintf(stderr, "FAIL %s: %zu segments, expected %zu\n", label,
                result->segment_count, expected);
    }
}

static void expect_segment(const char *label, const js_provider_result *result,
                           size_t index, js_segment_kind kind, double start,
                           double end, const char *provider)
{
    if (index >= result->segment_count) {
        g_failures++;
        fprintf(stderr, "FAIL %s: segment %zu missing\n", label, index);
        return;
    }
    const js_segment *segment = &result->segments[index];
    ASSERT_INT(segment->kind, kind);
    check_close(label, segment->start, start);
    check_close(label, segment->end, end);
    g_checks++;
    if (strcmp(segment->provider, provider) != 0) {
        g_failures++;
        fprintf(stderr, "FAIL %s: provider '%s', expected '%s'\n", label,
                segment->provider, provider);
    }
}

static void expect_names(const char *label, const js_provider_list *list,
                         const char *const *expected, size_t count)
{
    g_checks++;
    if (list->count != count) {
        g_failures++;
        fprintf(stderr, "FAIL %s: %zu names, expected %zu\n", label,
                list->count, count);
        return;
    }
    for (size_t idx = 0; idx < count; idx++) {
        g_checks++;
        if (!list->names[idx] || strcmp(list->names[idx], expected[idx]) != 0) {
            g_failures++;
            fprintf(stderr, "FAIL %s: name %zu is '%s', expected '%s'\n",
                    label, idx, list->names[idx] ? list->names[idx] : "(null)",
                    expected[idx]);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Fixtures                                                            */
/* ------------------------------------------------------------------ */

static const char *const FIX_INTRODB_FULL =
    "{\"intro\":{\"start_sec\":10,\"end_sec\":40},"
    "\"recap\":{\"start_sec\":0,\"end_sec\":5},"
    "\"outro\":{\"start_sec\":1400,\"end_sec\":1500},"
    "\"post_credits\":{\"start_sec\":1500,\"end_sec\":1520}}";

static const char *const FIX_INTRODB_MS =
    "{\"intro\":{\"start_ms\":10500,\"end_ms\":40500}}";

static const char *const FIX_INTRODB_EMPTY = "{}";

static const char *const FIX_INTRODB_INVALID_SPAN =
    "{\"intro\":{\"start_sec\":40,\"end_sec\":40},"
    "\"recap\":{\"end_sec\":30}}";

static const char *const FIX_INTRODB_CLAMP =
    "{\"outro\":{\"start_sec\":90,\"end_sec\":130}}";

static const char *const FIX_INTRODB_CLAMP_EDGE =
    "{\"outro\":{\"start_sec\":90,\"end_sec\":101}}";

static const char *const FIX_INTRODB_CLAMP_JUST_OVER =
    "{\"outro\":{\"start_sec\":90,\"end_sec\":101.5}}";

static const char *const FIX_THEINTRODB_FULL =
    "{\"intro\":[{\"start_ms\":10000,\"end_ms\":40000}],"
    "\"recap\":[{\"start_ms\":0,\"end_ms\":5000}],"
    "\"credits\":[{\"start_ms\":1420000,\"end_ms\":1500000}],"
    "\"preview\":[{\"start_ms\":1500000,\"end_ms\":1560000}]}";

static const char *const FIX_THEINTRODB_EMPTY =
    "{\"intro\":[],\"recap\":[],\"credits\":[],\"preview\":[]}";

static const char *const FIX_THEINTRODB_DUPLICATE =
    "{\"intro\":[{\"start_ms\":1000,\"end_ms\":2000},"
    "{\"start_ms\":3000,\"end_ms\":4000}]}";

static const char *const FIX_SKIPDB_FULL =
    "{\"segments\":{"
    "\"intro\":{\"start_ms\":10000,\"end_ms\":40000},"
    "\"recap\":{\"start_ms\":0,\"end_ms\":5000},"
    "\"outro\":{\"start_ms\":0,\"end_ms\":0},"
    "\"preview\":{\"start_ms\":1480000,\"end_ms\":1520000}}}";

static const char *const FIX_SKIPDB_EMPTY = "{\"segments\":{}}";

static const char *const FIX_ANISKIP_FULL =
    "{\"found\":true,\"results\":["
    "{\"skipType\":\"op\",\"interval\":{\"startTime\":10,\"endTime\":40}},"
    "{\"skipType\":\"ed\",\"interval\":{\"startTime\":1400,\"endTime\":1480}},"
    "{\"skipType\":\"recap\",\"interval\":{\"startTime\":0,\"endTime\":8}}]}";

static const char *const FIX_ANISKIP_MIXED =
    "{\"found\":true,\"results\":["
    "{\"skipType\":\"mixed-op\",\"interval\":{\"startTime\":5,\"endTime\":35}},"
    "{\"skipType\":\"mixed-ed\",\"interval\":{\"startTime\":100,\"endTime\":140}}]}";

static const char *const FIX_ANISKIP_NOT_FOUND =
    "{\"found\":false,\"results\":[]}";

static const char *const FIX_ANISKIP_EMPTY_RESULTS =
    "{\"found\":true,\"results\":[]}";

static const char *const FIX_ANISKIP_UNKNOWN =
    "{\"found\":true,\"results\":["
    "{\"skipType\":\"mixed-opening\",\"interval\":{\"startTime\":1,\"endTime\":9}},"
    "{\"skipType\":\"op\",\"interval\":{\"startTime\":10,\"endTime\":40}}]}";

/* ------------------------------------------------------------------ */
/* Media helpers                                                       */
/* ------------------------------------------------------------------ */

static void media_tv(js_media *media)
{
    js_media_init(media);
    media->is_tv = true;
    media->season = 1;
    media->episode = 2;
    media->imdb = js_strdup("tt1234567");
}

static void media_movie(js_media *media)
{
    js_media_init(media);
    media->imdb = js_strdup("tt7654321");
    media->duration = 7200.0;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

static void test_config(void)
{
    js_provider_config config;
    js_provider_config_init(&config);

    ASSERT_INT(config.timeout_sec, 8);
    ASSERT(config.theintrodb_key == NULL);
    ASSERT(config.introdb_key == NULL);
    ASSERT(config.skipdb_key == NULL);
    ASSERT(config.tmdb_key == NULL);
    ASSERT(config.priority_tv == NULL);
    ASSERT(config.priority_movie == NULL);
    ASSERT(config.priority_anime == NULL);

    config.introdb_key = js_strdup("intro-key");
    config.theintrodb_key = js_strdup("theintrodb-key");
    config.skipdb_key = js_strdup("skipdb-key");
    config.tmdb_key = js_strdup("tmdb-key");
    config.priority_tv = js_strdup("introdb");
    config.priority_movie = js_strdup("skipdb");
    config.priority_anime = js_strdup("aniskip");
    ASSERT(config.introdb_key != NULL);

    js_provider_config_free(&config);
    ASSERT(config.introdb_key == NULL);
    ASSERT(config.theintrodb_key == NULL);
    ASSERT(config.skipdb_key == NULL);
    ASSERT(config.tmdb_key == NULL);
    ASSERT(config.priority_tv == NULL);
    ASSERT(config.priority_movie == NULL);
    ASSERT(config.priority_anime == NULL);
    ASSERT_INT(config.timeout_sec, 0);

    /* Freeing an already cleared config must be a no-op. */
    js_provider_config_free(&config);
}

/* ------------------------------------------------------------------ */
/* Provider lists                                                      */
/* ------------------------------------------------------------------ */

static const char *const DEFAULT_PRIORITY[] = {"introdb", "theintrodb",
                                               "skipdb"};
static const char *const ANIME_PRIORITY[] = {"aniskip", "introdb",
                                             "theintrodb", "skipdb"};
static const char *const CUSTOM_PRIORITY[] = {"skipdb", "introdb"};
static const char *const ONLY_INTRODB[] = {"introdb"};
static const char *const ONLY_SKIPDB[] = {"skipdb"};
static const char *const SKIPDB_ANISKIP[] = {"skipdb", "aniskip"};

static void test_list_defaults(void)
{
    js_provider_config config;
    js_provider_list list;
    js_media media;

    js_provider_config_init(&config);

    media_tv(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("tv defaults", &list, DEFAULT_PRIORITY, 3);
    js_provider_list_free(&list);
    ASSERT(list.names == NULL);
    ASSERT_INT(list.count, 0);

    js_media_free(&media);

    media_movie(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("movie defaults", &list, DEFAULT_PRIORITY, 3);
    js_provider_list_free(&list);
    js_media_free(&media);

    media_tv(&media);
    media.mal = 21;
    media.episode = 5;
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("anime defaults", &list, ANIME_PRIORITY, 4);
    js_provider_list_free(&list);

    /* Anime without an episode number must lose aniskip. */
    media.episode = 0;
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("anime without episode", &list, DEFAULT_PRIORITY, 3);
    js_provider_list_free(&list);
    js_media_free(&media);

    js_provider_config_free(&config);
}

static void test_list_custom(void)
{
    js_provider_config config;
    js_provider_list list;
    js_media media;

    js_provider_config_init(&config);
    config.priority_tv = js_strdup("  SKIPDB , IntroDB ,foo,skipdb,");

    media_tv(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("custom tv order", &list, CUSTOM_PRIORITY, 2);
    js_provider_list_free(&list);
    js_media_free(&media);

    free(config.priority_tv);
    config.priority_tv = js_strdup("aniskip,skipdb");

    media_tv(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("aniskip dropped without mal", &list, ONLY_SKIPDB, 1);
    js_provider_list_free(&list);
    js_media_free(&media);

    free(config.priority_tv);
    config.priority_tv = js_strdup("  , ,  ");

    media_tv(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("blank priority falls back", &list, DEFAULT_PRIORITY, 3);
    js_provider_list_free(&list);
    js_media_free(&media);

    js_provider_config_free(&config);

    /* Empty strings behave like unset values. */
    js_provider_config_init(&config);
    config.priority_movie = js_strdup("");
    media_movie(&media);
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("empty movie priority", &list, DEFAULT_PRIORITY, 3);
    js_provider_list_free(&list);
    js_media_free(&media);
    js_provider_config_free(&config);
}

static void test_list_anime_priority(void)
{
    js_provider_config config;
    js_provider_list list;
    js_media media;

    js_provider_config_init(&config);
    config.priority_anime = js_strdup("skipdb,aniskip");
    config.priority_tv = js_strdup("introdb");

    media_tv(&media);
    media.mal = 16498;
    media.episode = 3;
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("anime custom priority", &list, SKIPDB_ANISKIP, 2);
    js_provider_list_free(&list);

    /* The tv priority is used when the media is not anime. */
    media.mal = 0;
    media.episode = 3;
    ASSERT_INT(js_provider_list_for_media(&config, &media, &list), 0);
    expect_names("tv priority for non anime", &list, ONLY_INTRODB, 1);
    js_provider_list_free(&list);

    js_media_free(&media);
    js_provider_config_free(&config);
}

/* ------------------------------------------------------------------ */
/* introdb                                                             */
/* ------------------------------------------------------------------ */

static void test_parse_introdb(void)
{
    js_provider_result result;

    if (parse_fixture("introdb full", "introdb", FIX_INTRODB_FULL, 1520.0,
                      &result) == 0) {
        expect_count("introdb full", &result, 4);
        expect_segment("introdb intro", &result, 0, JS_SEG_INTRO, 10.0, 40.0,
                       "introdb");
        expect_segment("introdb recap", &result, 1, JS_SEG_RECAP, 0.0, 5.0,
                       "introdb");
        expect_segment("introdb outro", &result, 2, JS_SEG_OUTRO, 1400.0,
                       1500.0, "introdb");
        expect_segment("introdb post_credits", &result, 3,
                       JS_SEG_POST_CREDITS, 1500.0, 1520.0, "introdb");
    }
    result_free(&result);

    if (parse_fixture("introdb ms", "introdb", FIX_INTRODB_MS, 0.0,
                      &result) == 0) {
        expect_count("introdb ms", &result, 1);
        expect_segment("introdb ms intro", &result, 0, JS_SEG_INTRO, 10.5,
                       40.5, "introdb");
    }
    result_free(&result);

    if (parse_fixture("introdb empty", "introdb", FIX_INTRODB_EMPTY, 0.0,
                      &result) == 0) {
        expect_count("introdb empty", &result, 0);
        ASSERT(result.segments == NULL);
    }
    result_free(&result);

    if (parse_fixture("introdb invalid span", "introdb",
                      FIX_INTRODB_INVALID_SPAN, 0.0, &result) == 0) {
        expect_count("introdb invalid span", &result, 0);
    }
    result_free(&result);

    if (parse_fixture("introdb clamp", "introdb", FIX_INTRODB_CLAMP, 100.0,
                      &result) == 0) {
        expect_count("introdb clamp", &result, 1);
        expect_segment("introdb clamps outro", &result, 0, JS_SEG_OUTRO, 90.0,
                       100.0, "introdb");
    }
    result_free(&result);

    if (parse_fixture("introdb clamp edge", "introdb",
                      FIX_INTRODB_CLAMP_EDGE, 100.0, &result) == 0) {
        expect_count("introdb clamp edge", &result, 1);
        expect_segment("introdb keeps end within one second", &result, 0,
                       JS_SEG_OUTRO, 90.0, 101.0, "introdb");
    }
    result_free(&result);

    if (parse_fixture("introdb clamp over", "introdb",
                      FIX_INTRODB_CLAMP_JUST_OVER, 100.0, &result) == 0) {
        expect_count("introdb clamp over", &result, 1);
        expect_segment("introdb clamps just over", &result, 0, JS_SEG_OUTRO,
                       90.0, 100.0, "introdb");
    }
    result_free(&result);
}

/* ------------------------------------------------------------------ */
/* theintrodb                                                          */
/* ------------------------------------------------------------------ */

static void test_parse_theintrodb(void)
{
    js_provider_result result;

    if (parse_fixture("theintrodb full", "theintrodb", FIX_THEINTRODB_FULL,
                      1560.0, &result) == 0) {
        expect_count("theintrodb full", &result, 4);
        expect_segment("theintrodb intro", &result, 0, JS_SEG_INTRO, 10.0,
                       40.0, "theintrodb");
        expect_segment("theintrodb recap", &result, 1, JS_SEG_RECAP, 0.0, 5.0,
                       "theintrodb");
        expect_segment("theintrodb credits", &result, 2, JS_SEG_OUTRO, 1420.0,
                       1500.0, "theintrodb");
        expect_segment("theintrodb preview", &result, 3, JS_SEG_PREVIEW,
                       1500.0, 1560.0, "theintrodb");
    }
    result_free(&result);

    if (parse_fixture("theintrodb empty lists", "theintrodb",
                      FIX_THEINTRODB_EMPTY, 0.0, &result) == 0) {
        expect_count("theintrodb empty lists", &result, 0);
    }
    result_free(&result);

    if (parse_fixture("theintrodb duplicate", "theintrodb",
                      FIX_THEINTRODB_DUPLICATE, 0.0, &result) == 0) {
        expect_count("theintrodb duplicate", &result, 2);
        expect_segment("theintrodb first intro", &result, 0, JS_SEG_INTRO,
                       1.0, 2.0, "theintrodb");
        expect_segment("theintrodb second intro", &result, 1, JS_SEG_INTRO,
                       3.0, 4.0, "theintrodb");
    }
    result_free(&result);
}

/* ------------------------------------------------------------------ */
/* skipdb                                                              */
/* ------------------------------------------------------------------ */

static void test_parse_skipdb(void)
{
    js_provider_result result;

    if (parse_fixture("skipdb full", "skipdb", FIX_SKIPDB_FULL, 1520.0,
                      &result) == 0) {
        expect_count("skipdb full", &result, 3);
        expect_segment("skipdb intro", &result, 0, JS_SEG_INTRO, 10.0, 40.0,
                       "skipdb");
        expect_segment("skipdb recap", &result, 1, JS_SEG_RECAP, 0.0, 5.0,
                       "skipdb");
        expect_segment("skipdb preview", &result, 2, JS_SEG_PREVIEW, 1480.0,
                       1520.0, "skipdb");
    }
    result_free(&result);

    if (parse_fixture("skipdb empty", "skipdb", FIX_SKIPDB_EMPTY, 0.0,
                      &result) == 0) {
        expect_count("skipdb empty", &result, 0);
    }
    result_free(&result);

    /* A missing segments object is not an error. */
    if (parse_fixture("skipdb missing segments", "skipdb", "{}", 0.0,
                      &result) == 0) {
        expect_count("skipdb missing segments", &result, 0);
    }
    result_free(&result);
}

/* ------------------------------------------------------------------ */
/* aniskip                                                             */
/* ------------------------------------------------------------------ */

static void test_parse_aniskip(void)
{
    js_provider_result result;

    if (parse_fixture("aniskip full", "aniskip", FIX_ANISKIP_FULL, 1480.0,
                      &result) == 0) {
        expect_count("aniskip full", &result, 3);
        expect_segment("aniskip op", &result, 0, JS_SEG_INTRO, 10.0, 40.0,
                       "aniskip");
        expect_segment("aniskip ed", &result, 1, JS_SEG_OUTRO, 1400.0, 1480.0,
                       "aniskip");
        expect_segment("aniskip recap", &result, 2, JS_SEG_RECAP, 0.0, 8.0,
                       "aniskip");
    }
    result_free(&result);

    if (parse_fixture("aniskip mixed", "aniskip", FIX_ANISKIP_MIXED, 0.0,
                      &result) == 0) {
        expect_count("aniskip mixed", &result, 2);
        expect_segment("aniskip mixed op", &result, 0, JS_SEG_INTRO, 5.0, 35.0,
                       "aniskip");
        expect_segment("aniskip mixed ed", &result, 1, JS_SEG_OUTRO, 100.0,
                       140.0, "aniskip");
    }
    result_free(&result);

    if (parse_fixture("aniskip not found", "aniskip", FIX_ANISKIP_NOT_FOUND,
                      0.0, &result) == 0) {
        expect_count("aniskip not found", &result, 0);
    }
    result_free(&result);

    if (parse_fixture("aniskip empty results", "aniskip",
                      FIX_ANISKIP_EMPTY_RESULTS, 0.0, &result) == 0) {
        expect_count("aniskip empty results", &result, 0);
    }
    result_free(&result);

    if (parse_fixture("aniskip unknown type", "aniskip", FIX_ANISKIP_UNKNOWN,
                      0.0, &result) == 0) {
        expect_count("aniskip unknown type", &result, 1);
        expect_segment("aniskip skips unknown type", &result, 0,
                       JS_SEG_INTRO, 10.0, 40.0, "aniskip");
    }
    result_free(&result);
}

/* ------------------------------------------------------------------ */
/* Invalid input                                                       */
/* ------------------------------------------------------------------ */

static void expect_failure(const char *label, const char *provider,
                           const char *json)
{
    js_provider_result result;
    memset(&result, 0, sizeof result);

    int rc = js_provider_parse_response(provider, json, strlen(json), 0.0,
                                        &result);
    g_checks++;
    if (rc != -1) {
        g_failures++;
        fprintf(stderr, "FAIL %s: returned %d, expected -1\n", label, rc);
    }
    g_checks++;
    if (result.ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s: ok is true after failure\n", label);
    }
    g_checks++;
    if (result.error[0] == '\0') {
        g_failures++;
        fprintf(stderr, "FAIL %s: no error message\n", label);
    }
    result_free(&result);
}

static void test_parse_invalid(void)
{
    expect_failure("truncated json", "introdb", "{\"intro\": {\"start_sec\":10");
    expect_failure("plain text", "introdb", "not json");
    expect_failure("trailing garbage", "introdb", "{\"intro\":{}} trailing");
    expect_failure("empty body", "introdb", "");
    expect_failure("unbalanced brackets", "skipdb", "{\"segments\":{]}");
    expect_failure("root array", "theintrodb", "[]");

    js_provider_result result;
    memset(&result, 0, sizeof result);
    ASSERT_INT(js_provider_parse_response("unknown", "{}", 2, 0.0, &result),
                 -1);
    ASSERT(!result.ok);
    ASSERT(strcmp(result.error, "unknown provider") == 0);
    result_free(&result);

    /* A NULL result pointer is rejected, not dereferenced. */
    ASSERT_INT(js_provider_parse_response("introdb", "{}", 2, 0.0, NULL),
                 -1);
}

static void test_list_guards(void)
{
    js_provider_config config;
    js_provider_list list;
    js_media media;

    js_provider_config_init(&config);
    media_tv(&media);

    ASSERT_INT(js_provider_list_for_media(&config, &media, NULL), -1);
    ASSERT_INT(js_provider_list_for_media(&config, NULL, &list), -1);
    ASSERT_INT(js_provider_list_for_media(NULL, &media, &list), -1);

    js_media_free(&media);
    js_provider_config_free(&config);
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(void)
{
    test_config();
    test_list_defaults();
    test_list_custom();
    test_list_anime_priority();
    test_list_guards();
    test_parse_introdb();
    test_parse_theintrodb();
    test_parse_skipdb();
    test_parse_aniskip();
    test_parse_invalid();

    if (g_failures != 0) {
        fprintf(stderr, "test_providers: %d of %d checks failed\n", g_failures,
                g_checks);
        return 1;
    }
    printf("test_providers: %d checks passed\n", g_checks);
    return 0;
}
