/*
 * Mosaic — graphics backend registry contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/graphics/SoftwareSurface.h>

#include <iostream>
#include <set>
#include <string>

using namespace mosaic::graphics;

namespace {
int fail(const char* message) {
    std::cerr << "graphics_backend_test: " << message << '\n';
    return 1;
}
}  // namespace

int main() {
    const auto backends = GraphicsBridge::enumerateBackends();
    if (backends.size() != 7) return fail("backend registry size changed unexpectedly");

    std::set<std::string> names;
    for (const auto& info : backends) {
        if (info.name.empty() || !names.emplace(info.name).second) {
            return fail("backend names must be unique and non-empty");
        }
    }

    if (!GraphicsBridge::supportsBackend(Backend::SoftwareRaster) ||
        !GraphicsBridge::supportsBackend(Backend::Headless)) {
        return fail("portable fallback backends must always be available");
    }

    BackendRequirements raster;
    raster.guestAPI = GraphicsAPI::Raster;
    raster.presentation = false;
    raster.offscreen = true;
    if (!GraphicsBridge::backendSatisfies(Backend::SoftwareRaster, raster)) {
        return fail("software raster backend rejected its implemented surface");
    }
    raster.presentation = true;
    if (GraphicsBridge::backendSatisfies(Backend::SoftwareRaster, raster)) {
        return fail("software raster backend advertised presentation without a presenter");
    }

    BackendRequirements headless;
    headless.presentation = false;
    headless.offscreen = true;
    if (GraphicsBridge::backendSatisfies(Backend::Headless, headless)) {
        return fail("headless backend must require explicit opt-in");
    }
    headless.allowHeadless = true;
    if (!GraphicsBridge::backendSatisfies(Backend::Headless, headless)) {
        return fail("explicit headless requirements were rejected");
    }

    BackendRequirements noTranslationVulkan;
    noTranslationVulkan.guestAPI = GraphicsAPI::Vulkan;
    noTranslationVulkan.presentation = false;
    noTranslationVulkan.offscreen = true;
    noTranslationVulkan.allowTranslation = false;
    if (GraphicsBridge::backendSatisfies(Backend::MoltenVK, noTranslationVulkan)) {
        return fail("MoltenVK bypassed the translation policy");
    }

    GraphicsBridge bridge;
    bridge.setPreferredBackend(Backend::SoftwareRaster);
    raster.presentation = false;
    const auto selectedRaster = bridge.selectBackend(raster);
    if (!selectedRaster.has_value() || *selectedRaster != Backend::SoftwareRaster) {
        return fail("usable preferred software backend was not selected");
    }

    bridge.setPreferredBackend(Backend::Headless);
    const auto selectedHeadless = bridge.selectBackend(headless);
    if (!selectedHeadless.has_value() || *selectedHeadless != Backend::Headless) {
        return fail("explicit preferred headless backend was not selected");
    }

    if (GraphicsBridge::supportsBackend(Backend::NativeMetal)) {
        BackendRequirements metal;
        metal.guestAPI = GraphicsAPI::Metal;
        if (!GraphicsBridge::backendSatisfies(Backend::NativeMetal, metal)) {
            return fail("available Metal backend rejected Metal guest requirements");
        }
    }

    SoftwareSurface surface;
    if (!surface.resize(4, 3) || surface.bytes().size() != 4u * 3u * 4u) {
        return fail("software surface allocation failed");
    }
    surface.clear(1, 2, 3, 4);
    uint8_t rgba[4] = {};
    if (!surface.readPixel(3, 2, rgba) ||
        rgba[0] != 1 || rgba[1] != 2 || rgba[2] != 3 || rgba[3] != 4) {
        return fail("software surface clear/read contract failed");
    }
    if (!surface.writePixel(1, 1, 9, 8, 7, 6) ||
        !surface.readPixel(1, 1, rgba) ||
        rgba[0] != 9 || rgba[1] != 8 || rgba[2] != 7 || rgba[3] != 6) {
        return fail("software surface write/read contract failed");
    }
    if (surface.writePixel(4, 0, 0, 0, 0, 0) ||
        surface.readPixel(0, 3, rgba)) {
        return fail("software surface accepted an out-of-bounds pixel");
    }
    if (surface.resize(0, 1) ||
        surface.resize(SoftwareSurface::kMaximumDimension,
                       SoftwareSurface::kMaximumDimension)) {
        return fail("software surface allocation bounds are not enforced");
    }

    std::cout << "graphics backend contracts: ok\n";
    return 0;
}
