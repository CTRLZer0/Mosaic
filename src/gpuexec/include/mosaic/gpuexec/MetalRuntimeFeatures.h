/*
 * Mosaic — Metal runtime feature discovery
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: SDK-independent observation of public Metal capabilities exposed by
 * the runtime. The probe never creates experimental Metal objects and never
 * invokes private API; it only inspects Objective-C selectors/classes/protocols
 * after obtaining the default Metal device.
 * Changelog:
 * - 2026-09-01: initial Metal 4/iOS 27 runtime capability surface.
 */
#pragma once

#include <cstdint>

namespace mosaic::gpuexec {

struct MetalRuntimeFeatures {
    uint32_t probeVersion = 1;
    bool metalDevice = false;

    // Metal 4 core execution model.
    bool metal4CommandQueue = false;
    bool metal4CommandQueueDescriptor = false;
    bool commandAllocators = false;
    bool metal4CommandBufferFactory = false;
    bool argumentTables = false;
    bool commitFeedback = false;

    // Compilation/caching facilities relevant to XEC hot tiers.
    bool compilerControl = false;
    bool pipelineDataSetHarvesting = false;
    bool stitchedLibraries = false;
    bool binaryArchives = false;
    bool metal4Archives = false;
    bool dynamicLibraries = false;

    // Persistent guest-memory/resource-management facilities.
    bool residencySets = false;
    bool placementSparseBuffers = false;
    bool gpuTimestampFrequency = false;

    [[nodiscard]] bool metal4Core() const noexcept {
        return metal4CommandQueue && commandAllocators && metal4CommandBufferFactory;
    }
};

/// Observes the public Metal surface registered by the current OS without
/// requiring the build SDK to contain the corresponding declarations. This is
/// intentionally a feature probe rather than an OS-version check: availability
/// is device/runtime dependent and no selector is invoked except the stable
/// MTLCreateSystemDefaultDevice entry point.
[[nodiscard]] MetalRuntimeFeatures probeMetalRuntimeFeatures() noexcept;

}  // namespace mosaic::gpuexec
