/*
 * Mosaic — Android graphics surface adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds Android SurfaceView-style rendering to Mosaic's existing
 *         WindowServer and graphics-provider infrastructure. GLES may render
 *         directly into a capability-shared IOSurface; SurfaceSlot remains the
 *         bounded fallback for CPU and non-capable transports.
 * Changelog:
 * - 2026-08-31: add capability-gated zero-copy ANGLE/IOSurface presentation.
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
#include <mosaic/graphics/SharedSurfaceTransport.h>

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

    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);
    static core::Status create(std::shared_ptr<AndroidPlatformBackend> backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);

    core::Status resize(uint32_t width, uint32_t height);
    core::Status makeCurrent();
    core::Status clearCurrent();
    void* resolveSymbol(std::string_view symbol) const noexcept;

    core::Status presentBGRA(std::span<const uint8_t> pixels,
                             uint32_t sourceStride);

    /// Presents the current GLES framebuffer. When an anonymous XPC shared-
    /// surface transport and ANGLE IOSurface client buffers are available this
    /// publishes only a generation after GPU completion; no pixels touch CPU
    /// memory. Otherwise it uses the original bounded SurfaceSlot readback.
    core::Status presentGLESFrame();

    AndroidGraphicsAPI api() const noexcept { return config_.api; }
    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    const AndroidGraphicsSelection& selection() const noexcept { return selection_; }
    bool hasGLESContext() const noexcept { return angleContext_ != nullptr; }
    bool ownsBackendLifetime() const noexcept { return backendOwner_ != nullptr; }
    bool zeroCopyPresentation() const noexcept { return zeroCopyBound_; }

private:
    struct AngleContextDeleter {
        void operator()(MOSAICAngleContext* context) const noexcept {
            if (context != nullptr) (void)MOSAICAngleContextDestroy(context);
        }
    };
    struct SharedSurfaceDeleter {
        void operator()(MOSAICSharedIOSurface* surface) const noexcept {
            MOSAICSharedIOSurfaceDestroy(surface);
        }
    };
    using AngleContextPtr = std::unique_ptr<MOSAICAngleContext, AngleContextDeleter>;
    using SharedSurfacePtr = std::unique_ptr<MOSAICSharedIOSurface, SharedSurfaceDeleter>;

    static core::Status createInternal(AndroidPlatformBackend& backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       AndroidGraphicsSurfaceConfig config,
                                       AndroidGraphicsSurface& out);
    core::Status presentGLESReadback();

    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    AndroidGraphicsSurfaceConfig config_;
    AndroidGraphicsSelection selection_;
    AngleContextPtr angleContext_;
    SharedSurfacePtr sharedSurface_;
    std::vector<uint8_t> readback_;
    uint32_t sharedGeneration_ = 0;
    bool zeroCopyBound_ = false;
};

}  // namespace mosaic::android
