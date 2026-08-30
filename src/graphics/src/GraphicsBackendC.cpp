/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates C ABI inputs and forwards them to the typed graphics
 * backend registry without exposing C++ layout or ownership across shims.
 * Changelog:
 * - 2026-08-30: expose allocation-free inventory and centralize process preference parsing.
 * - 2026-08-30: add Dawn/WebGPU, automatic preference and stricter input validation.
 * - 2026-08-30: initial implementation.
 */
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/GraphicsBridge.h>

#include <cstdlib>
#include <optional>
#include <string_view>

namespace mosaic::graphics {

static std::optional<Backend> backendFromRaw(uint32_t raw) noexcept {
    if (raw >= kGraphicsBackendCount) return std::nullopt;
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

static BackendRequirements typedRequirements(
    const MOSAICGraphicsBackendRequirements& requirements,
    GraphicsAPI api) noexcept {
    BackendRequirements typed;
    typed.guestAPI = api;
    typed.presentation = requirements.presentation != 0;
    typed.offscreen = requirements.offscreen != 0;
    typed.compute = requirements.compute != 0;
    typed.sharedContexts = requirements.sharedContexts != 0;
    typed.externalMemory = requirements.externalMemory != 0;
    typed.allowTranslation = requirements.allowTranslation != 0;
    typed.allowSoftware = requirements.allowSoftware != 0;
    typed.allowHeadless = requirements.allowHeadless != 0;
    return typed;
}

}  // namespace mosaic::graphics

extern "C" {

uint32_t MOSAICGraphicsBackendGetCount(void) {
    return static_cast<uint32_t>(mosaic::graphics::kGraphicsBackendCount);
}

int MOSAICGraphicsBackendGetInfo(uint32_t index, MOSAICGraphicsBackendInfo* info) {
    if (info == nullptr) return 0;
    const auto parsed = mosaic::graphics::backendFromRaw(index);
    if (!parsed.has_value()) return 0;
    const auto typed = mosaic::graphics::GraphicsBridge::backendInfo(*parsed);
    info->backend = static_cast<uint32_t>(typed.backend);
    info->guestAPIs = typed.capabilities.guestAPIs;
    info->priority = typed.priority;
    info->available = typed.available ? 1 : 0;
    info->presentation = typed.capabilities.presentation ? 1 : 0;
    info->offscreen = typed.capabilities.offscreen ? 1 : 0;
    info->compute = typed.capabilities.compute ? 1 : 0;
    info->sharedContexts = typed.capabilities.sharedContexts ? 1 : 0;
    info->externalMemory = typed.capabilities.externalMemory ? 1 : 0;
    info->nativeHostAPI = typed.capabilities.nativeHostAPI ? 1 : 0;
    info->translationLayer = typed.capabilities.translationLayer ? 1 : 0;
    info->software = typed.capabilities.software ? 1 : 0;
    info->name = typed.name.data();
    return 1;
}

int MOSAICGraphicsBackendIsAvailable(uint32_t backend) {
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    return parsed.has_value() && mosaic::graphics::GraphicsBridge::supportsBackend(*parsed) ? 1 : 0;
}

const char* MOSAICGraphicsBackendGetName(uint32_t backend) {
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return "invalid";
    return mosaic::graphics::GraphicsBridge::backendName(*parsed).data();
}

int MOSAICGraphicsBackendFromName(const char* name, uint32_t* backend) {
    if (name == nullptr || name[0] == '\0' || backend == nullptr) return 0;
    const auto parsed = mosaic::graphics::GraphicsBridge::backendFromName(name);
    if (!parsed.has_value()) return 0;
    *backend = static_cast<uint32_t>(*parsed);
    return 1;
}

uint32_t MOSAICGraphicsBackendProcessPreference(void) {
    const char* value = std::getenv("MOSAIC_GRAPHICS_BACKEND");
    if (value == nullptr || value[0] == '\0' ||
        std::string_view(value) == "auto" || std::string_view(value) == "automatic") {
        return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    }
    const auto parsed = mosaic::graphics::GraphicsBridge::backendFromName(value);
    return parsed.has_value()
        ? static_cast<uint32_t>(*parsed)
        : MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend) {
    if (requirements == nullptr || selectedBackend == nullptr) return 0;
    const auto api = mosaic::graphics::apiFromRaw(requirements->guestAPI);
    if (!api.has_value()) return 0;

    mosaic::graphics::GraphicsBridge bridge;
    if (preferredBackend != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC) {
        const auto preferred = mosaic::graphics::backendFromRaw(preferredBackend);
        if (!preferred.has_value()) return 0;
        bridge.setPreferredBackend(*preferred);
    }

    const auto selected = bridge.selectBackend(
        mosaic::graphics::typedRequirements(*requirements, *api));
    if (!selected.has_value()) return 0;
    *selectedBackend = static_cast<uint32_t>(*selected);
    return 1;
}

int MOSAICGraphicsSelectBackendForProcess(
    const MOSAICGraphicsBackendRequirements* requirements,
    uint32_t* selectedBackend) {
    return MOSAICGraphicsSelectBackend(requirements,
                                       MOSAICGraphicsBackendProcessPreference(),
                                       selectedBackend);
}

void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return nullptr;
    return mosaic::graphics::GraphicsBridge::resolveBackendSymbol(*parsed, std::string_view(symbol));
}

}  // extern "C"
