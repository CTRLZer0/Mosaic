/*
 * Mosaic — macOS login.framework compatibility surface.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * iOS has no loginwindow-managed macOS screen saver. Requests to allow or
 * suppress that surface are therefore successful no-ops; native iOS lifecycle
 * APIs remain authoritative for display and power policy.
 */

#include <stdint.h>

__attribute__((visibility("default")))
int32_t SACSetScreenSaverCanRun(int32_t canRun) {
    (void)canRun;
    return 0;
}
