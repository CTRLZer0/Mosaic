/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates C ABI inputs and forwards them to the typed graphics
 * backend registry without exposing C++ layout or ownership across shims.
 * Changelog:
 * - 2026-08-30: add Dawn/WebGPU, automatic preference and stricter input validation.
 * - 2026-08-30: initial implementation.
 */
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/GraphicsBridge.h>

#include <optional>
#include <string_view>

namespace mosaic::graphics {

static std::optional<Backend> backendFromRaw(uint32_t raw) noexcept {
    if (raw > static_cast<uint32_t>(Backend::DawnMetal)) return std::nullopt;
    return static_cast<Backend>(raw);
}

static std::optional<GraphicsAPI> apiFromRaw(uint32_t raw) noexcept {
    switch (raw) {
        case static_cast<uint32_t>(GraphicsAPI::Unknown): return GraphicsAPI::Unknown;
        case static_cast<uint32_t>(GraphicsAPI::Metal): return GraphicsAPI::Metal;
        case static_cast<uint32_t>(GraphicsAPI::OpenGL): return GraphicsAPI::OpenGL;
        case static_cast<uint32_t>(GraphicsAPI::OpenGLES): return GraphicsAPI::OpenGLES;
        case static_cast<uint32_t>(GraphicsAPI::Vulkan): return GraphicsAPI::Vulkan;
        case static_cast<uint32_t>(GraphicsAPI::Quartz2D): return GraphicsAPI::Quartz2D;
        case static_cast<uint32_t>(GraphicsAPI::Raster): return GraphicsAPI::Raster;
        case static_cast<uint32_t>(GraphicsAPI::WebGPU): return GraphicsAPI::WebGPU;
        default: return std::nullopt;
    }
}

}  // namespace mosaic::graphics

extern "C" {

int MOSAICGraphicsBackendIsAvailable(uint32_t backend) {
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    return parsed.has_value() && mosaic::graphics::GraphicsBridge::supportsBackend(*parsed) ? 1 : 0;
}

const char* MOSAICGraphicsBackendGetName(uint32_t backend) {
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return "invalid";
    return mosaic::graphics::GraphicsBridge::backendName(*parsed).data();
}

int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend) {
    if (requirements == nullptr || selectedBackend == nullptr) return 0;
    const auto api = mosaic::graphics::apiFromRaw(requirements->guestAPI);
    if (!api.has_value()) return 0;

    mosaic::graphics::BackendRequirements typed;
    typed.guestAPI = *api;
    typed.presentation = requirements->presentation != 0;
    typed.offscreen = requirements->offscreen != 0;
    typed.compute = requirements->compute != 0;
    typed.sharedContexts = requirements->sharedContexts != 0;
    typed.externalMemory = requirements->externalMemory != 0;
    typed.allowTranslation = requirements->allowTranslation != 0;
    typed.allowSoftware = requirements->allowSoftware != 0;
    typed.allowHeadless = requirements->allowHeadless != 0;

    mosaic::graphics::GraphicsBridge bridge;
    if (preferredBackend != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC) {
        const auto preferred = mosaic::graphics::backendFromRaw(preferredBackend);
        if (!preferred.has_value()) return 0;
        bridge.setPreferredBackend(*preferred);
    }

    const auto selected = bridge.selectBackend(typed);
    if (!selected.has_value()) return 0;
    *selectedBackend = static_cast<uint32_t>(*selected);
    return 1;
}

void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return nullptr;
    return mosaic::graphics::GraphicsBridge::resolveBackendSymbol(*parsed, std::string_view(symbol));
}

}  // extern "C"
