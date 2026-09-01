/*
 * Mosaic — graphics backend registry contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/BackendPolicy.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/graphics/SoftwareSurface.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

using namespace mosaic::graphics;

namespace {
int fail(const char* message) {
    std::cerr << "graphics_backend_test: " << message << '\n';
    return 1;
}

void setEnvironment(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) setenv(name, value, 1);
    else unsetenv(name);
#endif
}
}  // namespace

int main() {
    const auto backends = GraphicsBridge::enumerateBackends();
    if (backends.size() != kGraphicsBackendCount) {
        return fail("backend registry size does not match its public constant");
    }

    std::set<std::string> names;
    for (const auto& info : backends) {
        if (info.name.empty() || !names.emplace(info.name).second) {
            return fail("backend names must be unique and non-empty");
        }
    }
    if (GraphicsBridge::backendFromName("angle") != Backend::Angle ||
        GraphicsBridge::backendFromName("vulkan") != Backend::MoltenVK ||
        GraphicsBridge::backendFromName("webgpu") != Backend::DawnMetal ||
        GraphicsBridge::backendFromName("does-not-exist").has_value()) {
        return fail("backend name parsing is inconsistent");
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

    BackendRequirements quarantinedRaster;
    quarantinedRaster.guestAPI = GraphicsAPI::Raster;
    quarantinedRaster.presentation = false;
    quarantinedRaster.offscreen = true;
    quarantinedRaster.excludedBackends = graphicsBackendMask(Backend::SoftwareRaster);
    if (GraphicsBridge::backendSatisfies(Backend::SoftwareRaster, quarantinedRaster)) {
        return fail("backend quarantine mask was ignored");
    }

    GraphicsBridge bridge;
    bridge.setPreferredBackend(Backend::SoftwareRaster);
    raster.presentation = false;
    const auto selectedRaster = bridge.selectBackend(raster);
    if (!selectedRaster.has_value() || *selectedRaster != Backend::SoftwareRaster) {
        return fail("usable preferred software backend was not selected");
    }
    const auto rasterChain = bridge.rankBackends(raster);
    if (rasterChain.empty() || rasterChain.front() != Backend::SoftwareRaster) {
        return fail("ranked fallback chain disagrees with selected backend");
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

    // Dawn discovery must never be confused with a usable guest WebGPU ABI.
    const auto dawn = GraphicsBridge::backendInfo(Backend::DawnMetal);
    if (dawn.capabilities.guestRuntimeReady ||
        GraphicsBridge::backendSatisfies(Backend::DawnMetal,
                                         BackendRequirements{.guestAPI = GraphicsAPI::WebGPU})) {
        return fail("discovery-only Dawn backend became guest-selectable");
    }

    MOSAICGraphicsBackendInfo cDawn = {};
    if (!MOSAICGraphicsBackendGetInfo(MOSAICGraphicsBackendDawnMetal, &cDawn) ||
        cDawn.guestRuntimeReady != 0) {
        return fail("C ABI does not expose Dawn guest-runtime readiness");
    }

    MOSAICGraphicsBackendRequirements cRaster = {};
    cRaster.guestAPI = MOSAICGraphicsAPIRaster;
    cRaster.presentation = 0;
    cRaster.offscreen = 1;
    cRaster.allowTranslation = 1;
    cRaster.allowSoftware = 1;
    uint32_t cSelected = UINT32_MAX;
    if (!MOSAICGraphicsSelectBackend(&cRaster, MOSAICGraphicsBackendSoftwareRaster,
                                     &cSelected) ||
        cSelected != MOSAICGraphicsBackendSoftwareRaster) {
        return fail("C ABI did not preserve a usable preferred backend");
    }
    if (std::string(MOSAICGraphicsBackendGetName(cSelected)) != "software-raster" ||
        !MOSAICGraphicsBackendIsAvailable(cSelected)) {
        return fail("C ABI backend metadata is inconsistent");
    }

    uint32_t cRanked[MOSAIC_GRAPHICS_BACKEND_COUNT] = {};
    uint32_t cRankedCount = 0;
    setEnvironment("MOSAIC_GRAPHICS_BACKEND_RASTER", "software-raster");
    if (MOSAICGraphicsBackendProcessPreferenceForAPI(MOSAICGraphicsAPIRaster) !=
            MOSAICGraphicsBackendSoftwareRaster ||
        !MOSAICGraphicsRankBackendsForProcess(&cRaster, cRanked,
                                              MOSAIC_GRAPHICS_BACKEND_COUNT,
                                              &cRankedCount) ||
        cRankedCount == 0 || cRanked[0] != MOSAICGraphicsBackendSoftwareRaster) {
        return fail("per-API process preference did not drive the recovery chain");
    }

    setEnvironment("MOSAIC_GRAPHICS_DISABLE_BACKENDS", "software-raster");
    if ((MOSAICGraphicsBackendProcessExclusionMask() &
         graphicsBackendMask(Backend::SoftwareRaster)) == 0) {
        return fail("process backend quarantine was not parsed");
    }
    cRankedCount = 0;
    if (!MOSAICGraphicsRankBackendsForProcess(&cRaster, cRanked,
                                              MOSAIC_GRAPHICS_BACKEND_COUNT,
                                              &cRankedCount)) {
        return fail("ranked process selection failed under quarantine");
    }
    if (cRankedCount > 0 && cRanked[0] == MOSAICGraphicsBackendSoftwareRaster) {
        return fail("quarantined software backend remained first in recovery chain");
    }
    setEnvironment("MOSAIC_GRAPHICS_BACKEND_RASTER", nullptr);
    setEnvironment("MOSAIC_GRAPHICS_DISABLE_BACKENDS", nullptr);

    cRaster.guestAPI = 0x80000000u;
    if (MOSAICGraphicsSelectBackend(&cRaster, MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
                                    &cSelected)) {
        return fail("C ABI accepted an unknown guest graphics API");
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
