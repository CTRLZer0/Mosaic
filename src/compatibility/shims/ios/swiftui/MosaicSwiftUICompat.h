/*
 * Mosaic — native SwiftUI augmentation facade ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable C ABI shared by the SwiftUI facade, runner diagnostics and
 * verified/generated semantic bridges.
 * Changelog:
 * - 2026-08-30: expose ABI-safe SwiftUI App.main interception state.
 * - 2026-08-30: initial bootstrap-state ABI.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_SWIFTUI_COMPAT_ABI_V1 1u

enum {
    MOSAIC_SWIFTUI_COMPAT_HAS_FRAME_KEY = 1u << 0,
    MOSAIC_SWIFTUI_COMPAT_HAS_RUNNER_GROUP = 1u << 1,
    MOSAIC_SWIFTUI_COMPAT_METAL_CAPTURE = 1u << 2,
    MOSAIC_SWIFTUI_COMPAT_EXTENSION_PROCESS = 1u << 3,
    MOSAIC_SWIFTUI_COMPAT_APP_MAIN_INTERPOSED = 1u << 4,
    MOSAIC_SWIFTUI_COMPAT_APP_MAIN_HOST_FALLBACK = 1u << 5,
    MOSAIC_SWIFTUI_COMPAT_APP_MAIN_BRIDGE_READY = 1u << 6,
};

typedef struct MosaicSwiftUICompatStateV1 {
    uint32_t abi_version;
    uint32_t flags;
    uint32_t preparation_count;
    uint32_t reserved;
} MosaicSwiftUICompatStateV1;

__attribute__((visibility("default")))
uint32_t MosaicSwiftUIPrepareGuest(void);

__attribute__((visibility("default")))
const MosaicSwiftUICompatStateV1* MosaicSwiftUICompatGetStateV1(void);

#ifdef __cplusplus
}
#endif
