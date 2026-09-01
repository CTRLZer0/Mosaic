/*
 * Mosaic — external MosaicXEC integration contract test.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <cassert>

#include <mosaic/exec/XECHostServices.h>
#include <mosaic/xec/XECHostAdapter.h>

int main() {
    mosaic::xec::installMosaicXECHostServices();
    const auto services = mosaic::exec::xecHostServices();

    // The host contract must install a provider even on hosts where the actual
    // Metal device is unavailable; availability is a runtime property.
    assert(services.nativeMetalDevice != nullptr);

    // Re-installation is idempotent and must not replace unrelated host hooks.
    const auto provider = services.nativeMetalDevice;
    mosaic::xec::installMosaicXECHostServices();
    assert(mosaic::exec::xecHostServices().nativeMetalDevice == provider);
    return 0;
}
