#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jumpskip/resolve.h"

#define ASSERT(condition)                                                          \
    do {                                                                           \
        if (!(condition)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int expect_clean(const char *input, const char *expected)
{
    char *clean = js_title_clean(input);
    int same = clean && strcmp(clean, expected) == 0;
    if (!same)
        fprintf(stderr, "clean '%s' -> '%s' (expected '%s')\n", input,
                clean ? clean : "(null)", expected);
    free(clean);
    return same;
}

int main(void)
{
    ASSERT(expect_clean("The.Expanse.2015.1080p.WEB-DL.x265-GROUP", "The Expanse"));
    ASSERT(expect_clean("Dune.Part.Two.2024.2160p.UHD.BluRay.x265", "Dune Part Two"));
    ASSERT(expect_clean("Show Name S01E02 1080p", "Show Name S01E02"));
    ASSERT(expect_clean("Meine%20Serie.S01E02.1080p", "Meine Serie S01E02"));
    ASSERT(expect_clean("Tatort%20M%C3%BCnster", "Tatort Münster"));
    ASSERT(expect_clean("Movie (2019)", "Movie"));
    ASSERT(expect_clean("[Group] Movie Name [1080p]", "Movie Name"));
    ASSERT(expect_clean("Blade.Runner.2049.2017", "Blade Runner 2049"));
    ASSERT(expect_clean("Severance - 2022 - Apple TV", "Severance"));
    ASSERT(expect_clean("Plain Title", "Plain Title"));
    ASSERT(expect_clean("", ""));
    ASSERT(js_title_clean(NULL) == NULL);

    ASSERT(js_title_score("The Expanse", "The Expanse", 2015, 2015, true) == 100);
    ASSERT(js_title_score("the expanse", "The Expanse", 0, 2015, true) > 80);
    ASSERT(js_title_score("Dune", "Dune Part Two", 2021, 2024, false) < 100);
    ASSERT(js_title_score("Dune", "Dune", 2021, 2024, false) == -100);
    ASSERT(js_title_score("Dune", "Dune", 2021, 2020, false) > 60);
    ASSERT(js_title_score("Show", "Show", 2019, 2018, true) == -100);
    ASSERT(js_title_score("Completely Different", "Other Title", 0, 0, false) < 60);
    ASSERT(js_title_score("", "Title", 0, 0, false) == -100);

    puts("resolve tests passed");
    return 0;
}
