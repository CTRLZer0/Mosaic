/*
 * Mosaic — Android graphics surface adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds Android SurfaceView-style rendering to Mosaic's existing
 *         WindowServer, graphics-provider and SurfaceSlot infrastructure.
 *         It owns no EGL/Vulkan loader and no runtime-specific compositor.
 * Changelog:
 * - 2026-08-31: retain production backend ownership across native/EGL surface lifetimes.
 * - 2026-08-31: initial Metal-first PlatformUI/GLES/Vulkan surface contract.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/Status.h>
#include <mosaic/graphics/AngleProvider.h>

namespace mosaic::android {

struct AndroidGraphicsSurfaceConfig {
    AndroidGraphicsAPI api = AndroidGraphicsAPI::PlatformUI;
    AndroidWindowID windowID = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    std::string inputKey;
};

class AndroidGraphicsSurface {
public:
    AndroidGraphicsSurface() = default;
    AndroidGraphicsSurface(const AndroidGraphicsSurface&) = delete;
    AndroidGraphicsSurface& operator=(const AndroidGraphicsSurface&) = delete;
    AndroidGraphicsSurface(AndroidGraphicsSurface&&) noexcept = default;
    AndroidGraphicsSurface& operator=(AndroidGraphicsSurface&&) noexcept = default;
    ~AndroidGraphicsSurface() = default;

    /// Non-owning adapter for stack-backed tests/tools.
    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);

    /// Production path. Retains the same Mosaic backend used by the runtime so
    /// an acquired ANativeWindow/EGL surface cannot outlive it and dereference a
    /// stale backend pointer after Activity/session teardown.
    static core::Status create(std::shared_ptr<AndroidPlatformBackend> backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);

    core::Status resize(uint32_t width, uint32_t height);
    core::Status makeCurrent();
    core::Status clearCurrent();
    void* resolveSymbol(std::string_view symbol) const noexcept;

    core::Status presentBGRA(std::span<const uint8_t> pixels,
                             uint32_t sourceStride);
    core::Status presentGLESFrame();

    AndroidGraphicsAPI api() const noexcept { return config_.api; }
    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    const AndroidGraphicsSelection& selection() const noexcept { return selection_; }
    bool hasGLESContext() const noexcept { return angleContext_ != nullptr; }
    bool ownsBackendLifetime() const noexcept { return backendOwner_ != nullptr; }

private:
    struct AngleContextDeleter {
        void operator()(MOSAICAngleContext* context) const noexcept {
            if (context != nullptr) (void)MOSAICAngleContextDestroy(context);
        }
    };
    using AngleContextPtr = std::unique_ptr<MOSAICAngleContext, AngleContextDeleter>;

    static core::Status createInternal(AndroidPlatformBackend& backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       AndroidGraphicsSurfaceConfig config,
                                       AndroidGraphicsSurface& out);

    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    AndroidGraphicsSurfaceConfig config_;
    AndroidGraphicsSelection selection_;
    AngleContextPtr angleContext_;
    std::vector<uint8_t> readback_;
};

}  // namespace mosaic::android
