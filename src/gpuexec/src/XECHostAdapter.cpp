/*
 * Mosaic — MosaicXEC host adapter
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/XECHostAdapter.h>

#include <mosaic/graphics/GraphicsBridge.h>

#if MOSAIC_USE_EXTERNAL_XEC
#include <mosaic/exec/XECHostServices.h>
#endif

namespace mosaic::gpuexec {

void installMosaicXECHostServices() noexcept {
#if MOSAIC_USE_EXTERNAL_XEC
    static const bool installed = []() noexcept {
        // Preserve any host diagnostic sink/context already installed by a
        // higher Mosaic layer while making graphics ownership authoritative.
        auto services = exec::xecHostServices();
        services.nativeMetalDevice = [](void*) noexcept -> void* {
            return graphics::GraphicsBridge::nativeMetalDevice();
        };
        exec::setXECHostServices(services);
        return true;
    }();
    (void)installed;
#endif
}

void* mosaicXECMetalDevice() noexcept {
#if MOSAIC_USE_EXTERNAL_XEC
    installMosaicXECHostServices();
    return exec::xecHostMetalDevice();
#else
    return graphics::GraphicsBridge::nativeMetalDevice();
#endif
}

}  // namespace mosaic::gpuexec
