#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jumpskip/providers.h"

#define ASSERT(condition)                                                          \
    do {                                                                           \
        if (!(condition)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int count_substring(const char *haystack, const char *needle)
{
    int count = 0;
    const char *cursor = haystack;
    while ((cursor = strstr(cursor, needle)) != NULL) {
        count++;
        cursor += strlen(needle);
    }
    return count;
}

int main(void)
{
    js_media media;
    memset(&media, 0, sizeof(media));
    media.title = "Test Show";
    media.imdb = "tt1234567";
    media.is_tv = true;
    media.season = 1;
    media.episode = 2;
    media.duration = 1420.0;

    char *json = NULL;

    /* introdb: tv intro */
    ASSERT(js_provider_submission_payload("introdb", &media, JS_SEG_INTRO,
                                          10.0, 40.0, 1420.0, &json) == 0);
    ASSERT(json != NULL);
    ASSERT(strstr(json, "\"segment_type\":\"intro\"") != NULL);
    ASSERT(strstr(json, "\"imdb_id\":\"tt1234567\"") != NULL);
    ASSERT(strstr(json, "\"is_movie\":false") != NULL);
    ASSERT(strstr(json, "\"season\":1") != NULL);
    ASSERT(strstr(json, "\"episode\":2") != NULL);
    ASSERT(count_substring(json, "imdb_id") == 1);
    free(json);

    /* introdb: outro maps to "outro", preview is not supported */
    ASSERT(js_provider_submission_payload("introdb", &media, JS_SEG_OUTRO,
                                          1300.0, 1390.0, 1420.0, &json) == 0);
    ASSERT(strstr(json, "\"segment_type\":\"outro\"") != NULL);
    free(json);
    ASSERT(js_provider_submission_payload("introdb", &media, JS_SEG_PREVIEW,
                                          1300.0, 1390.0, 1420.0, &json) == -1);
    ASSERT(js_provider_submission_payload("introdb", &media, JS_SEG_POST_CREDITS,
                                          1300.0, 1390.0, 1420.0, &json) == -1);

    /* theintrodb: credits, duration included only for sane runtimes */
    ASSERT(js_provider_submission_payload("theintrodb", &media, JS_SEG_OUTRO,
                                          1300.0, 1390.0, 1420.0, &json) == 0);
    ASSERT(strstr(json, "\"segment\":\"credits\"") != NULL);
    ASSERT(strstr(json, "\"type\":\"tv\"") != NULL);
    ASSERT(strstr(json, "\"video_duration_ms\":1420000") != NULL);
    ASSERT(count_substring(json, "imdb_id") == 1);
    free(json);
    ASSERT(js_provider_submission_payload("theintrodb", &media, JS_SEG_POST_CREDITS,
                                          1300.0, 1390.0, 1420.0, &json) == -1);
    ASSERT(js_provider_submission_payload("theintrodb", &media, JS_SEG_INTRO,
                                          10.0, 40.0, 60.0, &json) == 0);
    ASSERT(strstr(json, "video_duration_ms") == NULL);
    free(json);

    /* skipdb: milliseconds */
    ASSERT(js_provider_submission_payload("skipdb", &media, JS_SEG_INTRO,
                                          10.0, 40.0, 1420.0, &json) == 0);
    ASSERT(strstr(json, "\"start_ms\":10000") != NULL);
    ASSERT(strstr(json, "\"end_ms\":40000") != NULL);
    ASSERT(strstr(json, "\"duration_ms\":1420000") != NULL);
    free(json);
    ASSERT(js_provider_submission_payload("skipdb", &media, JS_SEG_POST_CREDITS,
                                          1300.0, 1390.0, 1420.0, &json) == -1);

    /* aniskip and unknown providers never submit */
    ASSERT(js_provider_submission_payload("aniskip", &media, JS_SEG_INTRO,
                                          10.0, 40.0, 1420.0, &json) == -1);
    ASSERT(js_provider_submission_payload("unknown", &media, JS_SEG_INTRO,
                                          10.0, 40.0, 1420.0, &json) == -1);
    ASSERT(!js_provider_supports_submission("aniskip", JS_SEG_INTRO));
    ASSERT(!js_provider_supports_submission("introdb", JS_SEG_PREVIEW));
    ASSERT(js_provider_supports_submission("skipdb", JS_SEG_PREVIEW));

    /* a movie without season/episode */
    js_media movie;
    memset(&movie, 0, sizeof(movie));
    movie.imdb = "tt7654321";
    movie.title = "Test Movie";
    movie.duration = 6000.0;
    ASSERT(js_provider_submission_payload("theintrodb", &movie, JS_SEG_INTRO,
                                          5.0, 30.0, 6000.0, &json) == 0);
    ASSERT(strstr(json, "\"type\":\"movie\"") != NULL);
    ASSERT(strstr(json, "season") == NULL);
    free(json);
    ASSERT(js_provider_submission_payload("introdb", &movie, JS_SEG_POST_CREDITS,
                                          5900.0, 5980.0, 6000.0, &json) == 0);
    ASSERT(strstr(json, "\"segment_type\":\"post-credits\"") != NULL);
    ASSERT(strstr(json, "\"is_movie\":true") != NULL);
    free(json);

    /* invalid spans and missing ids */
    ASSERT(js_provider_submission_payload("introdb", &media, JS_SEG_INTRO,
                                          40.0, 10.0, 1420.0, &json) == -1);
    js_media no_id;
    memset(&no_id, 0, sizeof(no_id));
    no_id.title = "No Id";
    ASSERT(js_provider_submission_payload("introdb", &no_id, JS_SEG_INTRO,
                                          10.0, 40.0, 1420.0, &json) == -1);

    puts("submission tests passed");
    return 0;
}
