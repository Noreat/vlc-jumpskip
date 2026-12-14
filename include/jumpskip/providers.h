#ifndef JUMPSKIP_PROVIDERS_H
#define JUMPSKIP_PROVIDERS_H

#include <stdbool.h>
#include <stddef.h>

#include "jumpskip/media.h"
#include "jumpskip/segment.h"

typedef struct {
    char *theintrodb_key;
    char *introdb_key;
    char *skipdb_key;
    char *tmdb_key;
    char *priority_tv;     /* comma separated, e.g. "introdb,theintrodb,skipdb" */
    char *priority_movie;
    char *priority_anime;  /* e.g. "aniskip,introdb" */
    int   timeout_sec;     /* default 8 */
} js_provider_config;

typedef struct {
    char             name[16];
    bool             ok;
    js_segment      *segments;
    size_t           segment_count;
    char             error[160];
} js_provider_result;

typedef struct {
    char  **names;
    size_t  count;
} js_provider_list;

void js_provider_config_init(js_provider_config *config);
void js_provider_config_free(js_provider_config *config);

/* Providers configured for the media type, in priority order. */
int js_provider_list_for_media(const js_provider_config *config, const js_media *media,
                               js_provider_list *out);
void js_provider_list_free(js_provider_list *list);

/*
 * Queries one provider over HTTP and normalizes the response. The caller owns
 * out->segments. Returns 0 when the request and response were handled, -1 on
 * transport errors (out->error describes the cause). A provider that reports
 * "nothing found" is not an error: ok stays true and segment_count is 0.
 */
int js_providers_query(const js_media *media, const char *provider,
                       const js_provider_config *config, js_provider_result *out);

/*
 * Pure response parser, exposed for tests. duration is used for segments whose
 * end is anchored to the end of the file (outros, previews).
 */
int js_provider_parse_response(const char *provider, const char *json, size_t length,
                               double duration, js_provider_result *out);

#endif
