/*
 * Mosaic — graphics backend selection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native Metal capability and compatibility-backend policy.
 * Changelog:
 * - 2026-08-27: expose the real host Metal device capability.
 */
#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::graphics {

void GraphicsBridge::setPreferredBackend(Backend backend) {
    backend_ = backend;
}

bool GraphicsBridge::supportsBackend(Backend backend) {
    switch (backend) {
        case Backend::NativeMetal:
            return nativeMetalAvailable();
        case Backend::Angle:
        case Backend::MoltenVK:
            return false;
    }
    return false;
}

#if !defined(__APPLE__)
bool GraphicsBridge::nativeMetalAvailable() {
    return false;
}
#endif

}  // namespace mosaic::graphics
