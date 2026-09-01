/*
 * Mosaic — C ABI for the translated carrier runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum mosaic_translated_stop_reason {
    MOSAIC_TRANSLATED_RETURNED = 0,
    MOSAIC_TRANSLATED_RUNTIME_EXIT = 1,
    MOSAIC_TRANSLATED_AOT_COVERAGE_FAILURE = 2,
    MOSAIC_TRANSLATED_STEP_LIMIT = 3,
    MOSAIC_TRANSLATED_RUNTIME_ERROR = 4,
} mosaic_translated_stop_reason;

typedef struct mosaic_translated_run_result {
    int32_t stop_reason;
    int32_t exit_code;
    uint64_t guest_pc;
    uint64_t runtime_value;
    uint64_t executed_blocks;
    char message[256];
} mosaic_translated_run_result;

/// Returns 1 for a valid precompiled Mosaic translated carrier and 0 otherwise.
/// The integer ABI is deliberate: dlsym consumers in Swift/C/C++ must not rely
/// on language-specific bool/_Bool representation at a runtime boundary.
int32_t mosaic_translated_carrier_probe(const void* image_header);

int32_t mosaic_translated_carrier_run(const void* image_header,
                                      int32_t argc,
                                      char* const* argv,
                                      char* const* envp,
                                      mosaic_translated_run_result* result);

/// Layout-independent form for language/runtime bridges. The executor owns its
/// internal result struct; callers receive primitive fields and a bounded UTF-8
/// message, so future additions to mosaic_translated_run_result do not alter
/// this ABI or require hard-coded offsets in Swift.
int32_t mosaic_translated_carrier_run_flat(
    const void* image_header,
    int32_t argc,
    char* const* argv,
    char* const* envp,
    int32_t* stop_reason,
    int32_t* exit_code,
    uint64_t* guest_pc,
    uint64_t* runtime_value,
    uint64_t* executed_blocks,
    char* message,
    size_t message_capacity);

#ifdef __cplusplus
}
#endif
