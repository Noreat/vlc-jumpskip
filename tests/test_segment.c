/*
 * Tests for the segment helpers. Plain C99, no framework.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jumpskip/segment.h"

#define ASSERT(cond)                                                          \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            return 1;                                                         \
        }                                                                     \
    } while (0)

#define ASSERT_INT(actual, expected)                                          \
    do {                                                                      \
        long a_ = (long)(actual);                                             \
        long e_ = (long)(expected);                                           \
        if (a_ != e_) {                                                       \
            printf("FAIL %s:%d: expected %ld, got %ld\n",                     \
                   __FILE__, __LINE__, e_, a_);                               \
            return 1;                                                         \
        }                                                                     \
    } while (0)

#define ASSERT_NEAR(actual, expected)                                         \
    do {                                                                      \
        double a_ = (actual);                                                 \
        double e_ = (expected);                                               \
        double d_ = a_ - e_;                                                  \
        if (d_ < 0.0)                                                         \
            d_ = -d_;                                                         \
        if (d_ > 1e-9) {                                                      \
            printf("FAIL %s:%d: expected %.9f, got %.9f\n",                   \
                   __FILE__, __LINE__, e_, a_);                               \
            return 1;                                                         \
        }                                                                     \
    } while (0)

#define ASSERT_STR(actual, expected)                                          \
    do {                                                                      \
        const char *a_ = (actual);                                            \
        const char *e_ = (expected);                                          \
        if (!a_ || !e_ || strcmp(a_, e_) != 0) {                              \
            printf("FAIL %s:%d: expected \"%s\", got \"%s\"\n",               \
                   __FILE__, __LINE__, e_ ? e_ : "(null)",                    \
                   a_ ? a_ : "(null)");                                       \
            return 1;                                                         \
        }                                                                     \
    } while (0)

int main(void)
{
    static const char *const names[] = {
        "intro", "recap", "outro", "preview", "post_credits",
    };
    js_segment_kind kind = JS_SEG_KIND_COUNT;

    /* kind name / parse roundtrip */
    for (int i = 0; i < JS_SEG_KIND_COUNT; i++) {
        ASSERT_STR(js_segment_kind_name((js_segment_kind)i), names[i]);
        ASSERT(js_segment_kind_parse(names[i], &kind));
        ASSERT_INT(kind, i);
    }
    ASSERT(js_segment_kind_parse("post-credits", &kind));
    ASSERT_INT(kind, JS_SEG_POST_CREDITS);
    ASSERT(js_segment_kind_parse("postcredits", &kind));
    ASSERT_INT(kind, JS_SEG_POST_CREDITS);
    ASSERT(js_segment_kind_parse("POST_CREDITS", &kind));
    ASSERT_INT(kind, JS_SEG_POST_CREDITS);
    ASSERT(js_segment_kind_parse("Intro", &kind));
    ASSERT_INT(kind, JS_SEG_INTRO);
    {
        js_segment_kind untouched = JS_SEG_OUTRO;

        ASSERT(!js_segment_kind_parse("nope", &untouched));
        ASSERT_INT(untouched, JS_SEG_OUTRO);
        ASSERT(!js_segment_kind_parse(NULL, &untouched));
        ASSERT(!js_segment_kind_parse("intro", NULL));
    }

    /* sorting is stable by start */
    {
        js_segment segments[4] = {
            {JS_SEG_INTRO, 30.0, 40.0, "a"},
            {JS_SEG_INTRO, 10.0, 20.0, "b"},
            {JS_SEG_INTRO, 20.0, 30.0, "c"},
            {JS_SEG_INTRO, 10.0, 15.0, "d"},
        };

        js_segments_sort(segments, 4);
        ASSERT_STR(segments[0].provider, "b");
        ASSERT_STR(segments[1].provider, "d");
        ASSERT_STR(segments[2].provider, "c");
        ASSERT_STR(segments[3].provider, "a");
        ASSERT_NEAR(segments[0].start, 10.0);
        ASSERT_NEAR(segments[1].start, 10.0);
        ASSERT_NEAR(segments[2].start, 20.0);
        ASSERT_NEAR(segments[3].start, 30.0);
    }

    /* position lookup on boundaries with epsilon */
    {
        js_segment segments[2] = {
            {JS_SEG_INTRO, 0.0, 10.0, "introdb"},
            {JS_SEG_RECAP, 10.0, 20.0, "introdb"},
        };

        ASSERT_INT(js_match_position(segments, 2, 5.0, 0.0), 0);
        ASSERT_INT(js_match_position(segments, 2, 0.0, 0.0), 0);
        ASSERT_INT(js_match_position(segments, 2, 10.0, 0.0), 1);
        ASSERT_INT(js_match_position(segments, 2, 9.999, 0.01), 1);
        ASSERT_INT(js_match_position(segments, 2, 20.0, 0.0), -1);
        ASSERT_INT(js_match_position(segments, 2, -0.005, 0.01), 0);
        ASSERT_INT(js_match_position(segments, 2, 100.0, 0.0), -1);
        ASSERT_INT(js_match_position(segments, 0, 5.0, 0.0), -1);
        ASSERT_INT(js_match_position(NULL, 0, 5.0, 0.0), -1);
    }

    /* overlapping segments: later start wins */
    {
        js_segment segments[3] = {
            {JS_SEG_INTRO, 10.0, 40.0, "a"},
            {JS_SEG_OUTRO, 20.0, 30.0, "b"},
            {JS_SEG_PREVIEW, 15.0, 18.0, "c"},
        };

        ASSERT_INT(js_match_position(segments, 3, 25.0, 0.0), 1);
        /* 16.0 is inside [10,40] and [15,18]: the later start wins. */
        ASSERT_INT(js_match_position(segments, 3, 16.0, 0.0), 2);
        ASSERT_INT(js_match_position(segments, 3, 12.0, 0.0), 0);
        ASSERT_INT(js_match_position(segments, 3, 35.0, 0.0), 0);
        ASSERT_INT(js_match_position(segments, 3, 45.0, 0.0), -1);
    }

    /* remaining seconds */
    {
        js_segment segments[2] = {
            {JS_SEG_INTRO, 10.0, 20.0, "a"},
            {JS_SEG_OUTRO, 100.0, 120.0, "b"},
        };

        ASSERT_NEAR(js_match_remaining(segments, 2, 10.0), 10.0);
        ASSERT_NEAR(js_match_remaining(segments, 2, 15.0), 5.0);
        ASSERT_NEAR(js_match_remaining(segments, 2, 19.9), 0.1);
        ASSERT_NEAR(js_match_remaining(segments, 2, 20.0), 0.0);
        ASSERT_NEAR(js_match_remaining(segments, 2, 5.0), 0.0);
        ASSERT_NEAR(js_match_remaining(segments, 2, 110.0), 10.0);
        ASSERT_NEAR(js_match_remaining(NULL, 0, 1.0), 0.0);
    }

    printf("test_segment: ok\n");
    return 0;
}
