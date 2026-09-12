/*
 * Mosaic â€” graphics backend registry and selection policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: portable backend capabilities and deterministic guest-API routing.
 * Changelog:
 * - 2026-08-30: promote Dawn to guest-ready only when the MWG facade reports a complete ABI.
 * - 2026-08-30: gate backend selection on guest-ABI/runtime readiness.
 * - 2026-08-30: expose deterministic ranked fallback chains and quarantine masks.
 * - 2026-08-30: add Dawn/WebGPU and per-guest-API backend ranking.
 * - 2026-08-30: add multi-backend capability descriptions and selection.
 * - 2026-08-27: expose the real host Metal device capability.
 */
#include <mosaic/graphics/GraphicsBridge.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <utility>

namespace mosaic::graphics {
namespace {

constexpr uint32_t apiMask(std::initializer_list<GraphicsAPI> apis) noexcept {
    uint32_t mask = 0;
    for (const auto api : apis) mask |= graphicsAPIMask(api);
    return mask;
}

BackendCapabilities capabilitiesFor(Backend backend) noexcept {
    switch (backend) {
        case Backend::NativeMetal:
            return {
                .guestAPIs = apiMask({GraphicsAPI::Metal}),
                .presentation = true,
                .offscreen = true,
                .compute = true,
                .sharedContexts = true,
                .externalMemory = false,
                .nativeHostAPI = true,
            };
        case Backend::Angle:
            return {
                .guestAPIs = apiMask({GraphicsAPI::OpenGL, GraphicsAPI::OpenGLES}),
                .presentation = true,
                .offscreen = true,
                .compute = false,
                .sharedContexts = true,
                .externalMemory = false,
                .nativeHostAPI = false,
                .translationLayer = true,
            };
        case Backend::MoltenVK:
            return {
                .guestAPIs = apiMask({GraphicsAPI::Vulkan}),
                .presentation = true,
                .offscreen = true,
                .compute = true,
                .sharedContexts = false,
                .externalMemory = false,
                .nativeHostAPI = false,
                .translationLayer = true,
            };
        case Backend::NativeOpenGL:
            return {
                .guestAPIs = apiMask({GraphicsAPI::OpenGL}),
                .presentation = true,
                .offscreen = true,
                .compute = false,
                .sharedContexts = true,
                .externalMemory = false,
                .nativeHostAPI = true,
            };
        case Backend::NativeOpenGLES:
            // Desktop OpenGL reaches this backend through Mosaic's semantic
            // NSOpenGL/OpenGL compatibility surface; OpenGLES can use it directly.
            return {
                .guestAPIs = apiMask({GraphicsAPI::OpenGL, GraphicsAPI::OpenGLES}),
                .presentation = true,
                .offscreen = true,
                .compute = false,
                .sharedContexts = true,
                .externalMemory = false,
                .nativeHostAPI = true,
            };
        case Backend::NativeCoreGraphics:
            return {
                .guestAPIs = apiMask({GraphicsAPI::Quartz2D, GraphicsAPI::Raster}),
                .presentation = true,
                .offscreen = true,
                .compute = false,
                .sharedContexts = false,
                .externalMemory = false,
                .nativeHostAPI = true,
            };
        case Backend::SoftwareRaster:
            return {
                .guestAPIs = apiMask({GraphicsAPI::Raster}),
                .presentation = false,
                .offscreen = true,
                .compute = false,
                .sharedContexts = false,
                .externalMemory = false,
                .nativeHostAPI = false,
                .translationLayer = false,
                .software = true,
            };
        case Backend::Headless:
            return {
                .guestAPIs = 0,
                .presentation = false,
                .offscreen = true,
                .compute = false,
                .sharedContexts = false,
                .externalMemory = false,
                .nativeHostAPI = false,
                .translationLayer = false,
                .software = false,
            };
        case Backend::DawnMetal:
            return {
                .guestAPIs = apiMask({GraphicsAPI::WebGPU}),
                .presentation = true,
                .offscreen = true,
                .compute = true,
                .sharedContexts = false,
                .externalMemory = false,
                .nativeHostAPI = false,
                .translationLayer = true,
                // backendInfo() replaces this with the live MWG readiness state.
                // Keeping the static default false ensures the portable core
                // never selects a provider merely because Dawn was discovered.
                .guestRuntimeReady = false,
            };
    }
    return {};
}

int priorityFor(Backend backend) noexcept {
    switch (backend) {
        case Backend::NativeMetal: return 100;
        case Backend::Angle: return 90;
        case Backend::MoltenVK: return 90;
        case Backend::NativeOpenGL: return 100;
        case Backend::NativeOpenGLES: return 90;
        case Backend::NativeCoreGraphics: return 90;
        case Backend::SoftwareRaster: return 25;
        case Backend::Headless: return 0;
        case Backend::DawnMetal: return 90;
    }
    return std::numeric_limits<int>::min();
}

int selectionScore(const BackendInfo& info, const BackendRequirements& requirements) noexcept {
    int score = info.priority;
    switch (requirements.guestAPI) {
        case GraphicsAPI::Metal:
            if (info.backend == Backend::NativeMetal) score += 40;
            break;
        case GraphicsAPI::OpenGL:
            // Prefer native desktop OpenGL when the host exposes it. ANGLE is
            // the portable translation fallback, followed by native GLES on
            // platforms such as iPadOS where desktop GL has no native API.
            if (info.backend == Backend::NativeOpenGL) score += 50;
            if (info.backend == Backend::Angle) score += 40;
            if (info.backend == Backend::NativeOpenGLES) score += 20;
            break;
        case GraphicsAPI::OpenGLES:
            if (info.backend == Backend::NativeOpenGLES) score += 40;
            if (info.backend == Backend::Angle) score += 20;
            break;
        case GraphicsAPI::Vulkan:
            if (info.backend == Backend::MoltenVK) score += 40;
            break;
        case GraphicsAPI::Quartz2D:
            if (info.backend == Backend::NativeCoreGraphics) score += 40;
            break;
        case GraphicsAPI::Raster:
            if (info.backend == Backend::NativeCoreGraphics) score += 30;
            if (info.backend == Backend::SoftwareRaster) score += 10;
            break;
        case GraphicsAPI::WebGPU:
            if (info.backend == Backend::DawnMetal) score += 40;
            break;
        case GraphicsAPI::Unknown:
            if (info.capabilities.nativeHostAPI) score += 10;
            if (info.capabilities.translationLayer) score -= 10;
            if (info.capabilities.software) score -= 20;
            break;
    }
    return score;
}

}  // namespace

void GraphicsBridge::setPreferredBackend(Backend backend) {
    backend_ = backend;
}

bool GraphicsBridge::supportsBackend(Backend backend) {
    switch (backend) {
        case Backend::NativeMetal: return nativeMetalAvailable();
        case Backend::NativeOpenGL: return nativeOpenGLAvailable();
        case Backend::Angle: return angleAvailable();
        case Backend::MoltenVK: return moltenVKAvailable();
        case Backend::NativeOpenGLES: return nativeOpenGLESAvailable();
        case Backend::NativeCoreGraphics: return nativeCoreGraphicsAvailable();
        case Backend::DawnMetal: return dawnAvailable();
        case Backend::SoftwareRaster:
        case Backend::Headless:
            return true;
    }
    return false;
}

BackendInfo GraphicsBridge::backendInfo(Backend backend) {
    auto capabilities = capabilitiesFor(backend);
    if (backend == Backend::DawnMetal) {
        // The WebGPU facade is a separate framework so the provider can remain
        // optional. Probe it at runtime instead of creating a link-time cycle.
        capabilities.guestRuntimeReady = dawnGuestFacadeReady();
    }
    return {
        .backend = backend,
        .name = backendName(backend),
        .available = supportsBackend(backend),
        .priority = priorityFor(backend),
        .capabilities = capabilities,
    };
}

std::vector<BackendInfo> GraphicsBridge::enumerateBackends() {
    static constexpr std::array<Backend, kGraphicsBackendCount> kBackends = {
        Backend::NativeMetal,
        Backend::NativeOpenGL,
        Backend::Angle,
        Backend::MoltenVK,
        Backend::NativeOpenGLES,
        Backend::NativeCoreGraphics,
        Backend::SoftwareRaster,
        Backend::Headless,
        Backend::DawnMetal,
    };

    std::vector<BackendInfo> result;
    result.reserve(kBackends.size());
    for (const auto backend : kBackends) result.push_back(backendInfo(backend));
    return result;
}

bool GraphicsBridge::backendSatisfies(Backend backend,
                                      const BackendRequirements& requirements) {
    if ((requirements.excludedBackends & graphicsBackendMask(backend)) != 0) return false;

    const BackendInfo info = backendInfo(backend);
    if (!info.available || !info.capabilities.guestRuntimeReady) return false;
    if (backend == Backend::Headless && !requirements.allowHeadless) return false;
    if (info.capabilities.translationLayer && !requirements.allowTranslation) return false;
    if (info.capabilities.software && !requirements.allowSoftware) return false;

    if (requirements.guestAPI != GraphicsAPI::Unknown &&
        (info.capabilities.guestAPIs & graphicsAPIMask(requirements.guestAPI)) == 0) {
        return false;
    }
    if (requirements.presentation && !info.capabilities.presentation) return false;
    if (requirements.offscreen && !info.capabilities.offscreen) return false;
    if (requirements.compute && !info.capabilities.compute) return false;
    if (requirements.sharedContexts && !info.capabilities.sharedContexts) return false;
    if (requirements.externalMemory && !info.capabilities.externalMemory) return false;
    return true;
}

std::vector<Backend> GraphicsBridge::rankBackends(
    const BackendRequirements& requirements) const {
    struct Candidate {
        Backend backend;
        int score;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(kGraphicsBackendCount);
    for (const auto& info : enumerateBackends()) {
        if (!backendSatisfies(info.backend, requirements)) continue;
        int score = selectionScore(info, requirements);
        // User/process preference is advisory but deterministic. Give it enough
        // weight to win whenever the backend actually satisfies the contract.
        if (info.backend == backend_) score += 1000;
        candidates.push_back({info.backend, score});
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& left, const Candidate& right) {
                         if (left.score != right.score) return left.score > right.score;
                         return static_cast<uint32_t>(left.backend) <
                                static_cast<uint32_t>(right.backend);
                     });

    std::vector<Backend> result;
    result.reserve(candidates.size());
    for (const auto& candidate : candidates) result.push_back(candidate.backend);
    return result;
}

std::optional<Backend> GraphicsBridge::selectBackend(
    const BackendRequirements& requirements) const {
    const auto ranked = rankBackends(requirements);
    return ranked.empty() ? std::nullopt : std::optional<Backend>(ranked.front());
}

std::string_view GraphicsBridge::backendName(Backend backend) noexcept {
    switch (backend) {
        case Backend::NativeMetal: return "metal";
        case Backend::NativeOpenGL: return "opengl-native";
        case Backend::Angle: return "angle-metal";
        case Backend::MoltenVK: return "moltenvk-metal";
        case Backend::NativeOpenGLES: return "opengles";
        case Backend::NativeCoreGraphics: return "coregraphics";
        case Backend::SoftwareRaster: return "software-raster";
        case Backend::Headless: return "headless";
        case Backend::DawnMetal: return "dawn-metal";
    }
    return "unknown";
}

std::optional<Backend> GraphicsBridge::backendFromName(std::string_view name) noexcept {
    if (name == "metal" || name == "native-metal") return Backend::NativeMetal;
    if (name == "opengl" || name == "native-opengl" || name == "opengl-native")
        return Backend::NativeOpenGL;
    if (name == "angle" || name == "angle-metal") return Backend::Angle;
    if (name == "moltenvk" || name == "moltenvk-metal" || name == "vulkan") return Backend::MoltenVK;
    if (name == "opengles" || name == "gles" || name == "eagl") return Backend::NativeOpenGLES;
    if (name == "coregraphics" || name == "quartz" || name == "quartz2d") return Backend::NativeCoreGraphics;
    if (name == "software" || name == "software-raster") return Backend::SoftwareRaster;
    if (name == "headless") return Backend::Headless;
    if (name == "dawn" || name == "dawn-metal" || name == "webgpu") return Backend::DawnMetal;
    return std::nullopt;
}

std::string_view GraphicsBridge::graphicsAPIName(GraphicsAPI api) noexcept {
    switch (api) {
        case GraphicsAPI::Unknown: return "unknown";
        case GraphicsAPI::Metal: return "metal";
        case GraphicsAPI::OpenGL: return "opengl";
        case GraphicsAPI::OpenGLES: return "opengles";
        case GraphicsAPI::Vulkan: return "vulkan";
        case GraphicsAPI::Quartz2D: return "quartz2d";
        case GraphicsAPI::Raster: return "raster";
        case GraphicsAPI::WebGPU: return "webgpu";
    }
    return "unknown";
}

#if !defined(__APPLE__) && !defined(_WIN32)
bool GraphicsBridge::nativeMetalAvailable() { return false; }
bool GraphicsBridge::nativeOpenGLAvailable() { return false; }
bool GraphicsBridge::nativeOpenGLESAvailable() { return false; }
bool GraphicsBridge::nativeCoreGraphicsAvailable() { return false; }
bool GraphicsBridge::angleAvailable() { return false; }
bool GraphicsBridge::moltenVKAvailable() { return false; }
bool GraphicsBridge::dawnAvailable() { return false; }
bool GraphicsBridge::dawnGuestFacadeReady() { return false; }
void* GraphicsBridge::resolveBackendSymbol(Backend, std::string_view) { return nullptr; }
void* GraphicsBridge::nativeMetalDevice() { return nullptr; }
#endif

}  // namespace mosaic::graphics
