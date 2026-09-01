/*
 * Mosaic — Metal XEC execution capabilities
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative, side-effect-free capability discovery for the
 * persistent XEC Metal runtime. It reuses the process-wide graphics device and
 * reports documented API/family availability without allocating command/event
 * resources or compiling probe pipelines.
 * Changelog:
 * - 2026-09-01: route external MosaicXEC through Mosaic's existing process-wide
 *   GraphicsBridge device provider.
 * - 2026-09-01: make capability discovery side-effect free; readiness belongs
 *   to sessions/artifacts rather than capability probes.
 * - 2026-09-01: collapse the duplicate MetalRuntimeCapabilities model into the
 *   public XEC capability snapshot consumed by scheduling.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/XECHostAdapter.h>
#include <mosaic/graphics/GraphicsBridge.h>

#if MOSAIC_USE_EXTERNAL_XEC
#include <mosaic/exec/XECHostServices.h>
#endif

#ifndef MOSAIC_HAS_METAL4_XEC
#define MOSAIC_HAS_METAL4_XEC 0
#endif

namespace mosaic::gpuexec {
namespace {

[[nodiscard]] std::string metalDeviceName(id<MTLDevice> device) {
    if (device == nil || device.name == nil) return {};
    const char* name = device.name.UTF8String;
    return name == nullptr ? std::string{} : std::string(name);
}

[[nodiscard]] id<MTLDevice> xecMetalDevice() {
#if MOSAIC_USE_EXTERNAL_XEC
    installMosaicXECHostServices();
    return (__bridge id<MTLDevice>)exec::xecHostMetalDevice();
#else
    return (__bridge id<MTLDevice>)graphics::GraphicsBridge::nativeMetalDevice();
#endif
}

}  // namespace

Capabilities queryGPUExecutionCapabilities() {
    Capabilities result;
    id<MTLDevice> device = xecMetalDevice();
    if (device == nil) return result;

    result.available = true;
    result.runtimeMetalCompilation = true;
    result.asynchronousCompilation = true;
    result.sharedStorage = true;
    result.hotBlockCompilation = true;
    result.deviceName = metalDeviceName(device);

    // These bits describe documented API availability, not successful resource
    // creation. Session/artifact construction remains the authoritative
    // readiness check and fails closed if a device cannot instantiate a path.
    if (@available(macOS 10.14, iOS 12.0, tvOS 12.0, *)) {
        result.sharedEvents = true;
        result.batchedDispatch = true;
        result.registerDataflow = true;
        result.indirectCompute = true;
    }
    if (@available(macOS 12.0, iOS 15.0, tvOS 15.0, *))
        result.dynamicFunctions = true;

    result.residencySets = false;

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
