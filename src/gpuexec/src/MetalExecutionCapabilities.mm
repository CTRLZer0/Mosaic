/*
 * Mosaic — Metal XEC execution capabilities
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative capability discovery for the persistent XEC Metal
 * runtime. It reuses the process-wide graphics device and never compiles a
 * second interpreter pipeline merely to discover features.
 * Changelog:
 * - 2026-09-01: collapse the duplicate MetalRuntimeCapabilities model into the
 *   public XEC capability snapshot consumed by scheduling.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalStitchCompiler.h>
#include <mosaic/graphics/GraphicsBridge.h>

#ifndef MOSAIC_HAS_METAL4_XEC
#define MOSAIC_HAS_METAL4_XEC 0
#endif

namespace mosaic::gpuexec {
namespace {

[[nodiscard]] bool functionStitchingAvailable() {
    static const bool available = [] {
        std::string diagnostic;
        return createMetalStitchCompiler(1, diagnostic) != nullptr;
    }();
    return available;
}

[[nodiscard]] std::string metalDeviceName(id<MTLDevice> device) {
    if (device == nil || device.name == nil) return {};
    const char* name = device.name.UTF8String;
    return name == nullptr ? std::string{} : std::string(name);
}

}  // namespace

Capabilities queryGPUExecutionCapabilities() {
    Capabilities result;
    id<MTLDevice> device = (__bridge id<MTLDevice>)
        graphics::GraphicsBridge::nativeMetalDevice();
    if (device == nil) return result;

    result.available = true;
    result.runtimeMetalCompilation = true;
    result.asynchronousCompilation = true;
    result.sharedStorage = true;
    result.sharedEvents = [device newSharedEvent] != nil;
    result.hotBlockCompilation = true;
    result.batchedDispatch = result.sharedEvents;
    result.registerDataflow = result.batchedDispatch;
    result.indirectCompute = result.batchedDispatch;
    result.dynamicFunctions = functionStitchingAvailable();
    result.residencySets = false;
    result.deviceName = metalDeviceName(device);

    result.submission.classicMetal = true;
    result.submission.classicXECSubmission = true;
    if (@available(macOS 13.0, iOS 16.0, *))
        result.submission.metal3Family = [device supportsFamily:MTLGPUFamilyMetal3];

#if MOSAIC_HAS_METAL4_XEC
    result.submission.metal4API = true;
    if (@available(macOS 26.0, iOS 26.0, *)) {
        result.submission.metal4Family = [device supportsFamily:MTLGPUFamilyMetal4];
        if (result.submission.metal4Family) {
            result.submission.groupedCommit = true;
            result.submission.reusableCommandBuffers = true;
            result.submission.reusableCommandAllocators = true;
        }
    }
#endif

    // API/family availability is not execution readiness. This flips only once
    // V3 routes real XEC work through the Metal 4 carrier under the same
    // ownership/ticket domain as classic Metal.
    result.submission.metal4XECSubmission = false;
    return result;
}

}  // namespace mosaic::gpuexec
