/*
 * Mosaic — curl tool entry adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Reuses curl's upstream curltool static-library internals to expose
 *         the full CLI without depending on an executable main() symbol.
 * Changelog: 2026-08-29 — initial adapter.
 */
#include "tool_cfgable.h"
#include "tool_libinfo.h"
#include "tool_main.h"
#include "tool_operate.h"
#include "tool_stderr.h"

#include <stdlib.h>
#include <string.h>

int mosaic_curl_main(int argc, char* argv[]) {
    CURLcode result = CURLE_OK;
    struct GlobalConfig global;
    int curlInitialized = 0;
    int configInitialized = 0;
    memset(&global, 0, sizeof(global));

    tool_init_stderr();

    // curl 8.14 exposes the same lifecycle as the upstream curl entry point,
    // but no longer has the old globalconf_init/globalconf_free helpers.
    global.showerror = FALSE;
    global.styled_output = TRUE;
    global.parallel_max = PARALLEL_DEFAULT;
    global.first = global.last =
        (struct OperationConfig*)calloc(1, sizeof(struct OperationConfig));
    if (global.first == NULL) return (int)CURLE_OUT_OF_MEMORY;

    result = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (!result) {
        curlInitialized = 1;
        result = get_libcurl_info();
        if (!result) {
            config_init(global.first);
            global.first->global = &global;
            configInitialized = 1;
            result = operate(&global, argc, argv);
        }
    }

    if (configInitialized) {
        config_free(global.last);
    } else {
        free(global.first);
    }
    if (global.trace_fopened && global.trace_stream != NULL) {
        fclose(global.trace_stream);
    }
    free(global.trace_dump);
    free(global.libcurl);
    curl_free(global.knownhosts);
    if (curlInitialized) {
        curl_global_cleanup();
    }
    return (int)result;
}
