/*
 * Mosaic — native Metal bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: host Metal device discovery for graphics consumers.
 * Changelog:
 * - 2026-08-27: use Apple's native GPU device when available.
 */
#import <Metal/Metal.h>

#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::graphics {

void* GraphicsBridge::forwardMetalDevice() {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    return (__bridge void*)device;
}

bool GraphicsBridge::nativeMetalAvailable() {
    return MTLCreateSystemDefaultDevice() != nil;
}

}  // namespace mosaic::graphics
