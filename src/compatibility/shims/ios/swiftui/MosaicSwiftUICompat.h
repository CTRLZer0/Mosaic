/*
 * Mosaic — native SwiftUI augmentation facade ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable C ABI shared by the SwiftUI facade, runner diagnostics and
 * verified/generated semantic bridges.
 * Changelog:
 * - 2026-08-31: expose generic App/Body type introspection state.
 * - 2026-08-30: distinguish semantic scene definitions from live instance ids.
 * - 2026-08-30: keep scene kind representation portable across C/ObjC/C++.
 * - 2026-08-30: add one versioned scene publication ABI for semantic bridges.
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
    MOSAIC_SWIFTUI_COMPAT_APP_TYPE_INSPECTED = 1u << 7,
};

typedef struct MosaicSwiftUICompatStateV1 {
    uint32_t abi_version;
    uint32_t flags;
    uint32_t preparation_count;
    uint32_t reserved;
} MosaicSwiftUICompatStateV1;

typedef uint32_t MosaicSwiftUISceneKindV1;
enum {
    MOSAIC_SWIFTUI_SCENE_WINDOW_GROUP_V1 = 0,
    MOSAIC_SWIFTUI_SCENE_WINDOW_V1 = 1,
    MOSAIC_SWIFTUI_SCENE_SETTINGS_V1 = 2,
    MOSAIC_SWIFTUI_SCENE_DOCUMENT_V1 = 3,
};

enum {
    MOSAIC_SWIFTUI_SCENE_VISIBLE_V1 = 1u << 0,
    MOSAIC_SWIFTUI_SCENE_FOCUSED_V1 = 1u << 1,
};

__attribute__((visibility("default")))
uint32_t MosaicSwiftUIPrepareGuest(void);

__attribute__((visibility("default")))
const MosaicSwiftUICompatStateV1* MosaicSwiftUICompatGetStateV1(void);

/// Creates one live scene instance through the existing runner control plane.
/// WindowGroup/Document may return multiple instance ids for one semantic_id;
/// Window/Settings singleton policy remains owned by SwiftUISceneCoordinator.
/// Returns 0 when the runner rejects or cannot publish the scene.
__attribute__((visibility("default")))
uint64_t MosaicSwiftUICreateSceneV1(
    MosaicSwiftUISceneKindV1 kind,
    uint32_t flags,
    const char* semantic_id,
    const char* title,
    double x,
    double y,
    double width,
    double height);

/// Mutates presentation metadata for an existing scene instance. Geometry,
/// focus and visibility are ultimately authoritative in WindowServer.
__attribute__((visibility("default")))
int32_t MosaicSwiftUIUpdateSceneV1(
    uint64_t instance_id,
    uint32_t flags,
    double x,
    double y,
    double width,
    double height);

/// Closes one live scene instance. This does not imply application termination
/// when other WindowGroup/Document instances remain active.
__attribute__((visibility("default")))
int32_t MosaicSwiftUICloseSceneV1(uint64_t instance_id);

#ifdef __cplusplus
}
#endif
