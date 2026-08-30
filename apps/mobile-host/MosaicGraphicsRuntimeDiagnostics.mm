/*
 * Mosaic — mobile graphics runtime diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: surfaces graphics backend discovery/readiness to the host log before
 * guest launch so Device Lab can distinguish provider and semantic failures.
 * Changelog:
 * - 2026-08-30: initial startup inventory bridge.
 */
#import <Foundation/Foundation.h>

#include <mosaic/graphics/GraphicsBackendC.h>

static const char* MosaicGraphicsRuntimeStateName(uint32_t state) {
    switch (state) {
        case MOSAICGraphicsRuntimeUnavailable: return "unavailable";
        case MOSAICGraphicsRuntimeDiscovered: return "discovered";
        case MOSAICGraphicsRuntimeReady: return "ready";
        default: return "unknown";
    }
}

__attribute__((constructor))
static void MosaicLogGraphicsRuntimeInventory(void) {
    const uint32_t count = MOSAICGraphicsBackendGetCount();
    for (uint32_t index = 0; index < count; ++index) {
        MOSAICGraphicsBackendInfo info = {};
        if (!MOSAICGraphicsBackendGetInfo(index, &info)) continue;
        const uint32_t state = MOSAICGraphicsBackendGetRuntimeState(info.backend);
        NSLog(@"[MosaicGraphics] backend=%s state=%s apis=0x%08x presentation=%u offscreen=%u compute=%u translation=%u software=%u",
              info.name != nullptr ? info.name : "<invalid>",
              MosaicGraphicsRuntimeStateName(state),
              info.guestAPIs,
              info.presentation,
              info.offscreen,
              info.compute,
              info.translationLayer,
              info.software);
    }
}
