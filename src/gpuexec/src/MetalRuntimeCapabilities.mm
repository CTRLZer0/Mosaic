/*
 * Mosaic — multi-Metal runtime capabilities (Apple)
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/MetalRuntimeCapabilities.h>
#include <mosaic/graphics/GraphicsBridge.h>

#ifndef MOSAIC_HAS_METAL4_XEC
#define MOSAIC_HAS_METAL4_XEC 0
#endif

namespace mosaic::gpuexec {

MetalRuntimeCapabilities queryMetalRuntimeCapabilities() {
    MetalRuntimeCapabilities result;
    id<MTLDevice> device = (__bridge id<MTLDevice>)
        graphics::GraphicsBridge::nativeMetalDevice();
    if (device == nil) return result;

    result.classicMetalAPI = true;
    result.classicXECSubmission = true;
    if (device.name != nil) {
        const char* name = device.name.UTF8String;
        if (name != nullptr) result.deviceName = name;
    }

    if (@available(macOS 13.0, iOS 16.0, *))
        result.metal3Family = [device supportsFamily:MTLGPUFamilyMetal3];

#if MOSAIC_HAS_METAL4_XEC
    result.metal4API = true;
    if (@available(macOS 26.0, iOS 26.0, *)) {
        result.metal4Family = [device supportsFamily:MTLGPUFamilyMetal4];
        if (result.metal4Family) {
            result.metal4GroupedCommit = true;
            result.metal4ReusableCommandBuffers = true;
            result.metal4ReusableCommandAllocators = true;
        }
    }
#endif

    // Keep false until the Metal 4 runtime carries real XEC compute through the
    // same V3 ownership/ticket domain. API availability alone is not execution readiness.
    result.metal4XECSubmission = false;
    return result;
}

}  // namespace mosaic::gpuexec
