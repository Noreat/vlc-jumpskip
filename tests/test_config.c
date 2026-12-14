#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "jumpskip/config.h"
#include "jumpskip/util.h"

#define ASSERT(condition)                                                          \
    do {                                                                           \
        if (!(condition)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int write_text(const char *path, const char *text)
{
    FILE *handle = fopen(path, "w");
    if (!handle)
        return -1;
    fputs(text, handle);
    fclose(handle);
    return 0;
}

int main(void)
{
    char template[] = "/tmp/jumpskip-config-XXXXXX";
    char *dir = mkdtemp(template);
    ASSERT(dir != NULL);

    char *path = js_path_join(dir, "config.ini");
    ASSERT(path != NULL);

    js_config config;
    js_config_init(&config);
    ASSERT(config.ttl_days == 30);
    ASSERT(config.providers.timeout_sec == 8);

    /* Missing file keeps defaults. */
    ASSERT(js_config_load(&config, path) == 0);
    ASSERT(config.ttl_days == 30);

    ASSERT(write_text(path,
        "# comment\n"
        "[cache]\n"
        "dir=/tmp/example\n"
        "ttl_days=7\n"
        "empty_ttl_days=2\n"
        "max_entries=50\n"
        "max_age_days=10\n"
        "\n"
        "[providers]\n"
        "priority_tv=introdb,skipdb\n"
        "introdb_key=secret\n"
        "timeout_sec=4\n"
        "\n"
        "[skip]\n"
        "auto_skip=yes\n"
        "epsilon=2.5\n"
        "\n"
        "[unknown]\n"
        "foo=bar\n") == 0);

    ASSERT(js_config_load(&config, path) == 0);
    ASSERT(strcmp(config.cache_dir, "/tmp/example") == 0);
    ASSERT(config.ttl_days == 7);
    ASSERT(config.empty_ttl_days == 2);
    ASSERT(config.max_entries == 50);
    ASSERT(config.max_age_days == 10);
    ASSERT(config.providers.timeout_sec == 4);
    ASSERT(config.providers.priority_tv != NULL);
    ASSERT(strcmp(config.providers.priority_tv, "introdb,skipdb") == 0);
    ASSERT(config.providers.introdb_key != NULL);
    ASSERT(strcmp(config.providers.introdb_key, "secret") == 0);
    ASSERT(config.auto_skip == true);
    ASSERT(config.epsilon > 2.4 && config.epsilon < 2.6);

    /* Invalid numbers keep the previous value. */
    ASSERT(write_text(path, "[cache]\nttl_days=abc\nmax_entries=-5\n") == 0);
    ASSERT(js_config_load(&config, path) == 0);
    ASSERT(config.ttl_days == 7);
    ASSERT(config.max_entries == 50);

    js_config_free(&config);
    unlink(path);
    free(path);
    rmdir(dir);
    puts("config tests passed");
    return 0;
}
