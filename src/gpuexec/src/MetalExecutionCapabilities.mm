/*
 * Mosaic — Metal XEC execution capabilities
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: capability projection for the persistent XEC Metal runtime. It reuses
 * the process-wide graphics device and never compiles a second interpreter
 * pipeline merely to discover features.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalRuntimeCapabilities.h>
#include <mosaic/gpuexec/MetalStitchCompiler.h>
#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::gpuexec {
namespace {

[[nodiscard]] bool functionStitchingAvailable() {
    static const bool available = [] {
        std::string diagnostic;
        return createMetalStitchCompiler(1, diagnostic) != nullptr;
    }();
    return available;
}

}  // namespace

Capabilities queryGPUExecutionCapabilities() {
    Capabilities result;
    id<MTLDevice> device = (__bridge id<MTLDevice>)
        graphics::GraphicsBridge::nativeMetalDevice();
    if (device == nil) return result;

    const MetalRuntimeCapabilities runtime = queryMetalRuntimeCapabilities();
    result.available = runtime.classicMetalAPI;
    result.runtimeMetalCompilation = result.available;
    result.asynchronousCompilation = result.available;
    result.sharedStorage = result.available;
    result.sharedEvents = [device newSharedEvent] != nil;
    result.hotBlockCompilation = result.available;
    result.batchedDispatch = result.hotBlockCompilation && result.sharedEvents;
    result.registerDataflow = result.batchedDispatch;
    result.indirectCompute = result.batchedDispatch;
    result.dynamicFunctions = result.available && functionStitchingAvailable();
    result.residencySets = false;
    result.deviceName = runtime.deviceName;
    result.submission = {
        .classicMetal = runtime.classicMetalAPI,
        .metal3Family = runtime.metal3Family,
        .metal4API = runtime.metal4API,
        .metal4Family = runtime.metal4Family,
        .classicXECSubmission = runtime.classicXECSubmission,
        .metal4XECSubmission = runtime.metal4XECSubmission,
        .groupedCommit = runtime.metal4GroupedCommit,
        .reusableCommandBuffers = runtime.metal4ReusableCommandBuffers,
        .reusableCommandAllocators = runtime.metal4ReusableCommandAllocators,
    };
    return result;
}

}  // namespace mosaic::gpuexec
