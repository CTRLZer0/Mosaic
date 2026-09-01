/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates C ABI inputs and forwards them to the typed graphics
 * backend registry without exposing C++ layout or ownership across shims.
 * Changelog:
 * - 2026-08-30: track thread-local current backend ownership for direct API facades.
 * - 2026-08-30: enforce quarantine/gates for direct selectors and per-API policy for automatic selection.
 * - 2026-08-30: expose unavailable/discovered/ready backend state.
 * - 2026-08-30: expose discovered-vs-guest-ready state in inventory.
 * - 2026-08-30: apply per-API process policy and expose ranked recovery chains.
 * - 2026-08-30: expose allocation-free inventory and centralize process preference parsing.
 * - 2026-08-30: add Dawn/WebGPU, automatic preference and stricter input validation.
 * - 2026-08-30: initial implementation.
 */
#include <mosaic/graphics/BackendPolicy.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/graphics/GraphicsDiagnostics.h>

#include <algorithm>
#include <array>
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

static std::optional<size_t> apiSlot(GraphicsAPI api) noexcept {
    switch (api) {
        case GraphicsAPI::Metal: return 0;
        case GraphicsAPI::OpenGL: return 1;
        case GraphicsAPI::OpenGLES: return 2;
        case GraphicsAPI::Vulkan: return 3;
        case GraphicsAPI::Quartz2D: return 4;
        case GraphicsAPI::Raster: return 5;
        case GraphicsAPI::WebGPU: return 6;
        case GraphicsAPI::Unknown: return std::nullopt;
    }
    return std::nullopt;
}

static thread_local std::array<uint32_t, 7> currentBackends = {
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
    MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
};

static BackendRequirements typedRequirements(
    const MOSAICGraphicsBackendRequirements& requirements,
    GraphicsAPI api) noexcept {
    BackendRequirements typed;
    typed.guestAPI = api;
    typed.excludedBackends = requirements.excludedBackends;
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

static uint32_t rawPreference(std::optional<Backend> backend) noexcept {
    return backend.has_value()
        ? static_cast<uint32_t>(*backend)
        : MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

static uint32_t rawRuntimeState(RuntimeState state) noexcept {
    switch (state) {
        case RuntimeState::Unavailable: return MOSAICGraphicsRuntimeUnavailable;
        case RuntimeState::Discovered: return MOSAICGraphicsRuntimeDiscovered;
        case RuntimeState::Ready: return MOSAICGraphicsRuntimeReady;
    }
    return MOSAICGraphicsRuntimeUnavailable;
}

static std::optional<Backend> defaultSymbolBackend(GraphicsAPI api) {
    MOSAICGraphicsBackendRequirements raw{};
    raw.guestAPI = static_cast<uint32_t>(api);
    raw.allowTranslation = 1;
    raw.allowSoftware = 0;
    raw.allowHeadless = 0;
    raw.presentation = api == GraphicsAPI::OpenGL || api == GraphicsAPI::OpenGLES ||
                       api == GraphicsAPI::Metal || api == GraphicsAPI::Vulkan ||
                       api == GraphicsAPI::WebGPU;
    raw.offscreen = raw.presentation;
    raw.sharedContexts = api == GraphicsAPI::OpenGL || api == GraphicsAPI::OpenGLES;

    const auto policy = BackendPolicy::fromEnvironment();
    auto bridge = policy.makeBridge(api);
    const auto ranked = bridge.rankBackends(policy.apply(typedRequirements(raw, api)));
    if (ranked.empty()) return std::nullopt;
    return ranked.front();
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
    info->guestRuntimeReady = typed.capabilities.guestRuntimeReady ? 1 : 0;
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

uint32_t MOSAICGraphicsBackendGetRuntimeState(uint32_t backend) {
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return MOSAICGraphicsRuntimeUnavailable;
    return mosaic::graphics::rawRuntimeState(
        mosaic::graphics::GraphicsDiagnostics::backend(*parsed).state);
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
    const auto policy = mosaic::graphics::BackendPolicy::fromEnvironment();
    return mosaic::graphics::rawPreference(
        policy.preferenceFor(mosaic::graphics::GraphicsAPI::Unknown));
}

uint32_t MOSAICGraphicsBackendProcessPreferenceForAPI(uint32_t guestAPI) {
    const auto api = mosaic::graphics::apiFromRaw(guestAPI);
    if (!api.has_value()) return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    const auto policy = mosaic::graphics::BackendPolicy::fromEnvironment();
    return mosaic::graphics::rawPreference(policy.preferenceFor(*api));
}

uint32_t MOSAICGraphicsBackendProcessExclusionMask(void) {
    return mosaic::graphics::BackendPolicy::fromEnvironment().excludedBackends();
}

int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend) {
    if (requirements == nullptr || selectedBackend == nullptr) return 0;
    const auto api = mosaic::graphics::apiFromRaw(requirements->guestAPI);
    if (!api.has_value()) return 0;

    const auto policy = mosaic::graphics::BackendPolicy::fromEnvironment();
    mosaic::graphics::GraphicsBridge bridge;
    if (preferredBackend != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC) {
        const auto preferred = mosaic::graphics::backendFromRaw(preferredBackend);
        if (!preferred.has_value()) return 0;
        bridge.setPreferredBackend(*preferred);
    } else {
        bridge = policy.makeBridge(*api);
    }

    // Even an explicitly preferred provider must respect process quarantine and
    // global safety gates. Preference is not an escape hatch from policy.
    const auto effective = policy.apply(
        mosaic::graphics::typedRequirements(*requirements, *api));
    const auto selected = bridge.selectBackend(effective);
    if (!selected.has_value()) return 0;
    *selectedBackend = static_cast<uint32_t>(*selected);
    return 1;
}

int MOSAICGraphicsSelectBackendForProcess(
    const MOSAICGraphicsBackendRequirements* requirements,
    uint32_t* selectedBackend) {
    return MOSAICGraphicsSelectBackend(requirements,
                                       MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
                                       selectedBackend);
}

int MOSAICGraphicsRankBackendsForProcess(
    const MOSAICGraphicsBackendRequirements* requirements,
    uint32_t* backends,
    uint32_t capacity,
    uint32_t* count) {
    if (requirements == nullptr || count == nullptr) return 0;
    const auto api = mosaic::graphics::apiFromRaw(requirements->guestAPI);
    if (!api.has_value()) return 0;

    const auto policy = mosaic::graphics::BackendPolicy::fromEnvironment();
    auto bridge = policy.makeBridge(*api);
    const auto ranked = bridge.rankBackends(policy.apply(
        mosaic::graphics::typedRequirements(*requirements, *api)));
    *count = static_cast<uint32_t>(ranked.size());
    if (backends == nullptr || capacity == 0) return 1;

    const uint32_t toWrite = std::min(capacity, *count);
    for (uint32_t index = 0; index < toWrite; ++index) {
        backends[index] = static_cast<uint32_t>(ranked[index]);
    }
    return 1;
}

int MOSAICGraphicsSetCurrentBackendForAPI(uint32_t guestAPI, uint32_t backend) {
    const auto api = mosaic::graphics::apiFromRaw(guestAPI);
    if (!api.has_value()) return 0;
    const auto slot = mosaic::graphics::apiSlot(*api);
    if (!slot.has_value()) return 0;
    if (backend != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC &&
        !mosaic::graphics::backendFromRaw(backend).has_value()) return 0;
    mosaic::graphics::currentBackends[*slot] = backend;
    return 1;
}

uint32_t MOSAICGraphicsGetCurrentBackendForAPI(uint32_t guestAPI) {
    const auto api = mosaic::graphics::apiFromRaw(guestAPI);
    if (!api.has_value()) return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    const auto slot = mosaic::graphics::apiSlot(*api);
    if (!slot.has_value()) return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    return mosaic::graphics::currentBackends[*slot];
}

void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    const auto parsed = mosaic::graphics::backendFromRaw(backend);
    if (!parsed.has_value()) return nullptr;
    return mosaic::graphics::GraphicsBridge::resolveBackendSymbol(*parsed, std::string_view(symbol));
}

void* MOSAICGraphicsResolveCurrentSymbol(uint32_t guestAPI, const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    const auto api = mosaic::graphics::apiFromRaw(guestAPI);
    if (!api.has_value()) return nullptr;

    const uint32_t current = MOSAICGraphicsGetCurrentBackendForAPI(guestAPI);
    if (current != MOSAIC_GRAPHICS_BACKEND_AUTOMATIC) {
        const auto backend = mosaic::graphics::backendFromRaw(current);
        if (!backend.has_value()) return nullptr;
        return mosaic::graphics::GraphicsBridge::resolveBackendSymbol(
            *backend, std::string_view(symbol));
    }

    const auto backend = mosaic::graphics::defaultSymbolBackend(*api);
    if (!backend.has_value()) return nullptr;
    return mosaic::graphics::GraphicsBridge::resolveBackendSymbol(
        *backend, std::string_view(symbol));
}

}  // extern "C"
