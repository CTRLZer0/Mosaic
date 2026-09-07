/*
 * Mosaic — curl tool entry adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "tool_cfgable.h"
#include "tool_libinfo.h"
#include "tool_main.h"
#include "tool_operate.h"
#include "tool_stderr.h"

#include <stdlib.h>
#include <string.h>

static CURLcode mosaic_curl_init(struct GlobalConfig *config) {
    CURLcode result = CURLE_OK;
    config->showerror = FALSE;
    config->styled_output = TRUE;
    config->parallel_max = PARALLEL_DEFAULT;
    config->first = config->last = malloc(sizeof(struct OperationConfig));
    if(!config->first) return CURLE_FAILED_INIT;

    result = curl_global_init(CURL_GLOBAL_DEFAULT);
    if(!result) result = get_libcurl_info();
    if(!result) {
        config_init(config->first);
        config->first->global = config;
        return CURLE_OK;
    }
    free(config->first);
    config->first = config->last = NULL;
    return result;
}

static void mosaic_curl_free(struct GlobalConfig *config) {
    curl_global_cleanup();
    tool_safefree(config->trace_dump);
    if(config->trace_fopened && config->trace_stream) fclose(config->trace_stream);
    config->trace_stream = NULL;
    tool_safefree(config->libcurl);
    if(config->last) config_free(config->last);
    config->first = config->last = NULL;
}

int mosaic_curl_main(int argc, char* argv[]) {
    CURLcode result = CURLE_OK;
    struct GlobalConfig global;
    memset(&global, 0, sizeof(global));
    tool_init_stderr();
    result = mosaic_curl_init(&global);
    if(!result) {
        result = operate(&global, argc, argv);
        mosaic_curl_free(&global);
    }
    return (int)result;
}
