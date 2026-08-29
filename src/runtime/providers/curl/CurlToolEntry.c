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
#include "tool_operate.h"
#include "tool_stderr.h"

int mosaic_curl_main(int argc, char* argv[]) {
    CURLcode result = CURLE_OK;
    tool_init_stderr();
    result = globalconf_init();
    if (!result) {
        result = operate(argc, argv);
        globalconf_free();
    }
    return (int)result;
}
