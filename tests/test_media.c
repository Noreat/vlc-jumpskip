/*
 * Tests for js_identify_path() and js_media_key(). Plain C99, no framework.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jumpskip/media.h"
#include "jumpskip/util.h"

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

#define ASSERT_NULL(actual)                                                   \
    do {                                                                      \
        const void *p_ = (const void *)(actual);                              \
        if (p_ != NULL) {                                                     \
            printf("FAIL %s:%d: expected NULL\n", __FILE__, __LINE__);        \
            return 1;                                                         \
        }                                                                     \
    } while (0)

int main(void)
{
    js_media media;
    char *key;

    /* 1. S01E02 in a filename. */
    ASSERT_INT(js_identify_path("/movies/The.Expanse.S01E02.1080p.mkv", NULL, &media), 0);
    ASSERT_STR(media.title, "The Expanse");
    ASSERT_INT(media.season, 1);
    ASSERT_INT(media.episode, 2);
    ASSERT(media.is_tv);
    ASSERT_INT(media.year, 0);
    ASSERT_NULL(media.imdb);
    js_media_free(&media);
    ASSERT_NULL(media.title);

    /* 2. 1x02 notation. */
    ASSERT_INT(js_identify_path("Show.1x02.Name.avi", NULL, &media), 0);
    ASSERT_STR(media.title, "Show");
    ASSERT_INT(media.season, 1);
    ASSERT_INT(media.episode, 2);
    ASSERT(media.is_tv);
    js_media_free(&media);

    /* 3. Release year, not a TV episode. */
    ASSERT_INT(js_identify_path("/data/Movie.Title.2019.1080p.mp4", NULL, &media), 0);
    ASSERT_STR(media.title, "Movie Title");
    ASSERT_INT(media.year, 2019);
    ASSERT_INT(media.season, 0);
    ASSERT_INT(media.episode, 0);
    ASSERT(!media.is_tv);
    js_media_free(&media);

    /* 4. IMDb id extraction (and the year after it). */
    ASSERT_INT(js_identify_path("Some.Movie.tt1234567.2019.mkv", NULL, &media), 0);
    ASSERT_STR(media.imdb, "tt1234567");
    ASSERT_STR(media.title, "Some Movie");
    ASSERT_INT(media.year, 2019);
    ASSERT(!media.is_tv);
    js_media_free(&media);

    /* 4b. Upper case id is stored lower case, upper case extension stripped. */
    ASSERT_INT(js_identify_path("Show.TT1234567.MKV", NULL, &media), 0);
    ASSERT_STR(media.imdb, "tt1234567");
    ASSERT_STR(media.title, "Show");
    js_media_free(&media);

    /* 5. Series folder: season from "Season 2", episode from "03 - Name". */
    ASSERT_INT(js_identify_path("/tv/Show/Season 2/03 - Name.mkv", NULL, &media), 0);
    ASSERT_STR(media.title, "Name");
    ASSERT_INT(media.season, 2);
    ASSERT_INT(media.episode, 3);
    ASSERT(media.is_tv);
    js_media_free(&media);

    /* 5b. "Season"/"Episode" wording inside the filename. */
    ASSERT_INT(js_identify_path("Show.Season.2.Episode.3.mkv", NULL, &media), 0);
    ASSERT_STR(media.title, "Show");
    ASSERT_INT(media.season, 2);
    ASSERT_INT(media.episode, 3);
    ASSERT(media.is_tv);
    js_media_free(&media);

    /* 6. Display title fallback when the filename carries no title. */
    ASSERT_INT(js_identify_path("/media/2019.mkv", "The Real Title", &media), 0);
    ASSERT_STR(media.title, "The Real Title");
    ASSERT_INT(media.year, 2019);
    ASSERT(!media.is_tv);
    js_media_free(&media);

    /* 6b. Too-short filename stem also falls back to the display title. */
    ASSERT_INT(js_identify_path("/media/x.mkv", "Real Movie", &media), 0);
    ASSERT_STR(media.title, "Real Movie");
    js_media_free(&media);

    /* 6c. NULL path: only the display title is available. */
    ASSERT_INT(js_identify_path(NULL, "Only Display", &media), 0);
    ASSERT_STR(media.title, "Only Display");
    js_media_free(&media);

    /* 7. Key for id based media. */
    js_media_init(&media);
    media.imdb = js_strdup("tt1234567");
    media.season = 1;
    media.episode = 2;
    media.is_tv = true;
    key = js_media_key(&media);
    ASSERT_STR(key, "imdb=tt1234567&s=1&e=2&tv=1");
    free(key);
    js_media_free(&media);

    /* 7b. Key for title only media (lower case, percent encoded). */
    js_media_init(&media);
    media.title = js_strdup("The Expanse");
    media.year = 2015;
    media.season = 1;
    media.episode = 2;
    media.is_tv = true;
    key = js_media_key(&media);
    ASSERT_STR(key, "title=the%20expanse&y=2015&s=1&e=2&tv=1");
    free(key);
    js_media_free(&media);

    /* 7c. Id order imdb, tmdb, tvdb, mal. */
    js_media_init(&media);
    media.imdb = js_strdup("tt1234567");
    media.tmdb = 1399;
    media.tvdb = 121361;
    media.mal = 7;
    key = js_media_key(&media);
    ASSERT_STR(key, "imdb=tt1234567&tmdb=1399&tvdb=121361&mal=7&s=0&e=0&tv=0");
    free(key);
    js_media_free(&media);

    /* 7d. Percent encoding keeps [a-z0-9-] and encodes the rest. */
    js_media_init(&media);
    media.title = js_strdup("A-B_C! (2019)");
    key = js_media_key(&media);
    ASSERT_STR(key, "title=a-b%5Fc%21%20%282019%29&y=0&s=0&e=0&tv=0");
    free(key);
    js_media_free(&media);

    /* 8. No identity at all: NULL key. */
    js_media_init(&media);
    ASSERT_NULL(js_media_key(&media));
    js_media_free(&media);

    /* 9. media_free releases and zeroes everything. */
    js_media_init(&media);
    media.title = js_strdup("Something");
    media.imdb = js_strdup("tt1234567");
    media.year = 2001;
    media.season = 3;
    media.episode = 4;
    media.is_tv = true;
    js_media_free(&media);
    ASSERT_NULL(media.title);
    ASSERT_NULL(media.imdb);
    ASSERT_INT(media.year, 0);
    ASSERT_INT(media.season, 0);
    ASSERT_INT(media.episode, 0);
    ASSERT(!media.is_tv);

    /* 10. Empty path without display title cannot be identified. */
    ASSERT_INT(js_identify_path("", NULL, &media), -1);
    ASSERT_NULL(media.title);

    /* 11. VLC file:// URIs are percent-decoded before parsing. */
    ASSERT_INT(js_identify_path("file:///media/Meine%20Serie.S01E02.1080p.WEB.mkv",
                                NULL, &media), 0);
    ASSERT_STR(media.title, "Meine Serie");
    ASSERT_INT(media.season, 1);
    ASSERT_INT(media.episode, 2);
    ASSERT(media.is_tv);
    js_media_free(&media);

    ASSERT_INT(js_identify_path("file://localhost/media/Show%20-%20S01E02.mkv",
                                NULL, &media), 0);
    ASSERT_STR(media.title, "Show");
    ASSERT_INT(media.season, 1);
    ASSERT_INT(media.episode, 2);
    js_media_free(&media);

    ASSERT_INT(js_identify_path("file:///media/Der%20Berg.%282019%29.mkv",
                                NULL, &media), 0);
    ASSERT_STR(media.title, "Der Berg");
    ASSERT_INT(media.year, 2019);
    ASSERT(!media.is_tv);
    js_media_free(&media);

    /* 12. German season/episode wording ("Staffel"/"Folge"). */
    ASSERT_INT(js_identify_path("file:///media/Serienname.Staffel.1.Folge.2.mkv",
                                NULL, &media), 0);
    ASSERT_STR(media.title, "Serienname");
    ASSERT_INT(media.season, 1);
    ASSERT_INT(media.episode, 2);
    ASSERT(media.is_tv);
    js_media_free(&media);

    ASSERT_INT(js_identify_path("/media/Serienname.Staffel.2/Folge%203.mkv",
                                NULL, &media), 0);
    ASSERT_INT(media.season, 2);
    js_media_free(&media);

    /* 13. Plain local paths keep literal percent sequences. */
    ASSERT_INT(js_identify_path("/media/Foo%20Bar.S01E02.mkv", NULL, &media), 0);
    ASSERT_STR(media.title, "Foo%20Bar");
    js_media_free(&media);

    printf("test_media: ok\n");
    return 0;
}
