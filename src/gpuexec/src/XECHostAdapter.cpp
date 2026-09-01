/*
 * Mosaic — MosaicXEC host adapter
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/XECHostAdapter.h>

#if MOSAIC_USE_EXTERNAL_XEC
#include <mutex>

#include <mosaic/exec/XECHostServices.h>
#include <mosaic/graphics/GraphicsBridge.h>
#endif

namespace mosaic::gpuexec {

void installMosaicXECHostServices() noexcept {
#if MOSAIC_USE_EXTERNAL_XEC
    static std::once_flag installed;
    std::call_once(installed, [] {
        exec::XECHostServices services;
        services.nativeMetalDevice = [](void*) noexcept -> void* {
            return graphics::GraphicsBridge::nativeMetalDevice();
        };
        exec::setXECHostServices(services);
    });
#endif
}

}  // namespace mosaic::gpuexec
