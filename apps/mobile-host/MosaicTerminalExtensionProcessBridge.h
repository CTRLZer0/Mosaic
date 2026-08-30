/*
 * Mosaic — experimental ExtensionFoundation terminal process bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Small C ABI between Objective-C++ terminal code and the optional
 *         Swift/iOS 26 AppExtensionProcess experiment.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Compile/runtime availability only. A true result does not guarantee that
/// the experimental extension is installed, approved, or launchable.
bool MOSAICExperimentalExtensionProcessAvailable(void);

/// Runs one cold AppExtensionProcess creation plus `warmIterations` XPC ping
/// round-trips. Returns a malloc-owned UTF-8 report suitable for the terminal.
/// The caller must release it with free(). Never call this on UIKit's main
/// thread because the implementation synchronously waits for async system APIs.
char* MOSAICExperimentalExtensionProcessBenchmark(int32_t warmIterations);

#ifdef __cplusplus
}
#endif
