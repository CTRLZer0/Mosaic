/*
 * Mosaic — Apple shared IOSurface backing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: creates bounded non-global IOSurface storage for zero-copy guest GPU
 *         presentation. Capability transfer is handled separately over XPC;
 *         global IOSurface IDs are deliberately not enabled.
 * Changelog:
 * - 2026-09-01: automatically release the current transport binding before destroy.
 */
#import <IOSurface/IOSurfaceObjC.h>

#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <limits>
#include <new>

namespace {

constexpr uint32_t kMaximumExtent = 8192u;
constexpr uint32_t kBGRAFourCC = 0x42475241u;  // 'BGRA'

bool validExtent(uint32_t width, uint32_t height) noexcept {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}

}  // namespace

struct MOSAICSharedIOSurface {
    IOSurface* __strong object = nil;
    uint32_t width = 0;
    uint32_t height = 0;
};

extern "C" {

MOSAICSharedIOSurface* MOSAICSharedIOSurfaceCreate(uint32_t width,
                                                  uint32_t height) {
    if (!validExtent(width, height) ||
        width > std::numeric_limits<uint32_t>::max() / 4u) {
        return nullptr;
    }
    const uint32_t bytesPerRow = width * 4u;
    // IOSurface property keys are stable string constants, but the
    // kIOSurface* symbols are macOS-only. Use the documented key strings so
    // the same source builds for both macOS and iOS SDKs.
    NSDictionary* properties = @{
        @"IOSurfaceWidth": @(width),
        @"IOSurfaceHeight": @(height),
        @"IOSurfaceBytesPerElement": @4,
        @"IOSurfaceBytesPerRow": @(bytesPerRow),
        @"IOSurfacePixelFormat": @(kBGRAFourCC),
    };
    IOSurface* object = [[IOSurface alloc] initWithProperties:properties];
    if (object == nil || object.width < width || object.height < height ||
        object.bytesPerRow < bytesPerRow) {
        return nullptr;
    }

    auto* surface = new (std::nothrow) MOSAICSharedIOSurface;
    if (surface == nullptr) return nullptr;
    surface->object = object;
    surface->width = width;
    surface->height = height;
    return surface;
}

void MOSAICSharedIOSurfaceDestroy(MOSAICSharedIOSurface* surface) {
    if (surface == nullptr) return;
    (void)MOSAICSharedSurfaceTransportUnbindSurface(surface);
    delete surface;
}

uint32_t MOSAICSharedIOSurfaceGetWidth(const MOSAICSharedIOSurface* surface) {
    return surface != nullptr ? surface->width : 0;
}

uint32_t MOSAICSharedIOSurfaceGetHeight(const MOSAICSharedIOSurface* surface) {
    return surface != nullptr ? surface->height : 0;
}

void* MOSAICSharedIOSurfaceGetObject(const MOSAICSharedIOSurface* surface) {
    return surface != nullptr && surface->object != nil
        ? (__bridge void*)surface->object : nullptr;
}

}  // extern "C"
