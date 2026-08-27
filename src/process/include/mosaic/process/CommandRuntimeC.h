/*
 * Mosaic — virtual command runtime C bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: C ABI consumed by the libSystem compatibility facade.
 * Changelog: 2026-08-27 — initial system/popen/pclose bridge.
 */
#pragma once

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

int mosaic_command_system(const char* command);
FILE* mosaic_command_popen(const char* command, const char* mode);
int mosaic_command_pclose(FILE* stream);

#ifdef __cplusplus
}
#endif
