/*
 * Mosaic — graphics backend registry and selection policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-API to host-backend capability discovery, deterministic
 * selection and native/translation backend symbol access.
 * Changelog:
 * - 2026-09-01: expose one process-wide native Metal device for runtime reuse.
 * - 2026-08-30: make Dawn guest-facade readiness dynamically discoverable.
 * - 2026-08-30: distinguish host discovery from guest-ABI readiness.
 * - 2026-08-30: expose ranked fallback chains and backend exclusion masks.
 * - 2026-08-30: add optional Dawn/WebGPU-to-Metal backend discovery.
 * - 2026-08-30: separate guest graphics APIs from host backends and add
 *   OpenGLES, CoreGraphics, software and headless backend capabilities.
 * - 2026-08-27: expose the real host Metal device capability.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mosaic::graphics {

enum class Backend : uint8_t {
    // Preserve the original values: they may already appear in local settings.
    NativeMetal = 0,
    Angle = 1,
    MoltenVK = 2,
    NativeOpenGLES = 3,
    NativeCoreGraphics = 4,
    SoftwareRaster = 5,
    Headless = 6,
    DawnMetal = 7,
    // Native desktop OpenGL. Appended to preserve all previously persisted IDs.
    NativeOpenGL = 8,
};

inline constexpr size_t kGraphicsBackendCount = 9;

constexpr uint32_t graphicsBackendMask(Backend backend) noexcept {
    return 1u << static_cast<uint32_t>(backend);
}

enum class GraphicsAPI : uint32_t {
    Unknown = 0,
    Metal = 1u << 0u,
    OpenGL = 1u << 1u,
    OpenGLES = 1u << 2u,
    Vulkan = 1u << 3u,
    Quartz2D = 1u << 4u,
    Raster = 1u << 5u,
    WebGPU = 1u << 6u,
};

constexpr uint32_t graphicsAPIMask(GraphicsAPI api) noexcept {
    return static_cast<uint32_t>(api);
}

struct BackendCapabilities {
    uint32_t guestAPIs = 0;
    bool presentation = false;
    bool offscreen = false;
    bool compute = false;
    bool sharedContexts = false;
    bool externalMemory = false;
    bool nativeHostAPI = false;
    bool translationLayer = false;
    bool software = false;
    // Host discovery only proves that a provider can be loaded. Selection is
    // allowed only when Mosaic also exposes the guest ABI/context contract.
    bool guestRuntimeReady = true;
};

struct BackendInfo {
    Backend backend = Backend::Headless;
    std::string_view name;
    bool available = false;
    int priority = 0;
    BackendCapabilities capabilities;
};

struct BackendRequirements {
    GraphicsAPI guestAPI = GraphicsAPI::Unknown;
    bool presentation = true;
    bool offscreen = false;
    bool compute = false;
    bool sharedContexts = false;
    bool externalMemory = false;
    bool allowTranslation = true;
    bool allowSoftware = true;
    bool allowHeadless = false;
    // Bitmask of Backend values that must not be selected. This is used by the
    // runtime quarantine policy for device/backend combinations that are known
    // to be unusable without leaking application-specific rules into shims.
    uint32_t excludedBackends = 0;
};

class GraphicsBridge {
public:
    /// Process-wide native Metal device owned by the graphics runtime. The
    /// opaque pointer is stable for the lifetime of the process on Apple hosts
    /// and keeps Metal headers out of the portable public ABI. Compute/runtime
    /// modules should reuse it instead of independently calling
    /// MTLCreateSystemDefaultDevice().
    static void* nativeMetalDevice();

    /// Compatibility entry point retained for existing bridge users.
    void* forwardMetalDevice() { return nativeMetalDevice(); }

    // Preference is advisory. Selection still validates runtime availability
    // and requirements before returning a backend.
    void setPreferredBackend(Backend backend);
    Backend preferredBackend() const noexcept { return backend_; }

    // Returns every compatible backend in deterministic preference order. The
    // first entry is exactly what selectBackend() returns. Exposing the chain
    // lets callers recover from context/device creation failure without
    // reimplementing backend scoring or silently changing policy.
    std::vector<Backend> rankBackends(const BackendRequirements& requirements) const;
    std::optional<Backend> selectBackend(const BackendRequirements& requirements) const;

    static bool supportsBackend(Backend backend);
    static BackendInfo backendInfo(Backend backend);
    static std::vector<BackendInfo> enumerateBackends();
    static bool backendSatisfies(Backend backend, const BackendRequirements& requirements);

    // Resolves entry points only from the selected backend. Optional translation
    // frameworks are discovered at runtime, so the core has no hard dependency
    // on ANGLE, MoltenVK or Dawn.
    static void* resolveBackendSymbol(Backend backend, std::string_view symbol);

    static std::string_view backendName(Backend backend) noexcept;
    static std::optional<Backend> backendFromName(std::string_view name) noexcept;
    static std::string_view graphicsAPIName(GraphicsAPI api) noexcept;

    static bool nativeMetalAvailable();
    static bool nativeOpenGLAvailable();
    static bool nativeOpenGLESAvailable();
    static bool nativeCoreGraphicsAvailable();
    static bool angleAvailable();
    static bool moltenVKAvailable();
    static bool dawnAvailable();

    // The provider can be discovered before a guest-facing facade exists. On
    // Apple platforms this probes the separately loaded MWG compatibility
    // framework through a tiny C readiness contract, avoiding a link-time cycle
    // between MosaicGraphicsRuntime and the WebGPU facade.
    static bool dawnGuestFacadeReady();

private:
    Backend backend_ = Backend::NativeMetal;
};

}  // namespace mosaic::graphics
