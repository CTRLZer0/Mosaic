/*
 * Mosaic — external MosaicXEC host integration contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/xec/XECHostAdapter.h>

#include <mosaic/exec/XECHostServices.h>
#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::xec {
namespace {

void* mosaicNativeMetalDevice(void*) noexcept {
    return graphics::GraphicsBridge::nativeMetalDevice();
}

}  // namespace

void installMosaicXECHostServices() noexcept {
    auto services = exec::xecHostServices();
    if (services.nativeMetalDevice == &mosaicNativeMetalDevice) return;

    // Preserve diagnostic/context providers installed by higher Mosaic layers;
    // this adapter owns only the graphics resource binding.
    services.nativeMetalDevice = &mosaicNativeMetalDevice;
    exec::setXECHostServices(services);
}

void* mosaicXECMetalDevice() noexcept {
    installMosaicXECHostServices();
    return exec::xecHostMetalDevice();
}

}  // namespace mosaic::xec
