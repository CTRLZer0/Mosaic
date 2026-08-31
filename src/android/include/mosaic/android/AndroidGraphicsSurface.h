/*
 * Mosaic — Android graphics surface adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds Android SurfaceView-style rendering to Mosaic's existing
 *         WindowServer and graphics-provider infrastructure. GLES drawables are
 *         independent from EGL contexts and may render directly into a secure
 *         capability-shared IOSurface; SurfaceSlot remains the bounded fallback.
 * Changelog:
 * - 2026-08-31: split GLES drawable ownership from optional default contexts.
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

    /// Convenience path for framework/standalone callers. GLES gets one default
    /// detached ANGLE context plus an independent drawable.
    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);
    static core::Status create(std::shared_ptr<AndroidPlatformBackend> backend,
                               AndroidGraphicsSurfaceConfig config,
                               AndroidGraphicsSurface& out);

    /// EGL/WSI path. Creates only the drawable/presentation target; the caller
    /// owns EGLContext/share-group lifetime and binds it with MOSAICAngleMakeCurrent.
    static core::Status createDrawable(AndroidPlatformBackend& backend,
                                       AndroidGraphicsSurfaceConfig config,
                                       AndroidGraphicsSurface& out);
    static core::Status createDrawable(std::shared_ptr<AndroidPlatformBackend> backend,
                                       AndroidGraphicsSurfaceConfig config,
                                       AndroidGraphicsSurface& out);

    core::Status resize(uint32_t width, uint32_t height);
    core::Status makeCurrent();
    core::Status clearCurrent();
    void* resolveSymbol(std::string_view symbol) const noexcept;

    core::Status presentBGRA(std::span<const uint8_t> pixels,
                             uint32_t sourceStride);

    /// Convenience swap for callers using this object's default GLES context.
    core::Status presentGLESFrame();

    /// Swap/publish for EGL semantic callers after they have already made their
    /// own detached context current on this drawable. Never changes EGLContext.
    core::Status presentCurrentGLESFrame();

    AndroidGraphicsAPI api() const noexcept { return config_.api; }
    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    const AndroidGraphicsSelection& selection() const noexcept { return selection_; }
    bool hasGLESContext() const noexcept { return angleContext_ != nullptr; }
    bool hasGLESDrawable() const noexcept { return angleSurface_ != nullptr; }
    bool ownsBackendLifetime() const noexcept { return backendOwner_ != nullptr; }
    bool zeroCopyPresentation() const noexcept { return zeroCopyBound_; }

    /// Provider drawable identity for Android EGL only. Ownership remains here.
    MOSAICAngleSurface* angleSurface() const noexcept { return angleSurface_.get(); }

private:
    struct AngleContextDeleter {
        void operator()(MOSAICAngleContext* context) const noexcept {
            if (context != nullptr) (void)MOSAICAngleContextDestroy(context);
        }
    };
    struct AngleSurfaceDeleter {
        void operator()(MOSAICAngleSurface* surface) const noexcept {
            if (surface != nullptr) (void)MOSAICAngleSurfaceDestroy(surface);
        }
    };
    struct SharedSurfaceDeleter {
        void operator()(MOSAICSharedIOSurface* surface) const noexcept {
            MOSAICSharedIOSurfaceDestroy(surface);
        }
    };
    using AngleContextPtr = std::unique_ptr<MOSAICAngleContext, AngleContextDeleter>;
    using AngleSurfacePtr = std::unique_ptr<MOSAICAngleSurface, AngleSurfaceDeleter>;
    using SharedSurfacePtr = std::unique_ptr<MOSAICSharedIOSurface, SharedSurfaceDeleter>;

    static core::Status createInternal(AndroidPlatformBackend& backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       AndroidGraphicsSurfaceConfig config,
                                       bool createDefaultContext,
                                       AndroidGraphicsSurface& out);
    core::Status presentGLESReadback(bool ensureDefaultContext);

    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    AndroidGraphicsSurfaceConfig config_;
    AndroidGraphicsSelection selection_;

    // Destruction order is deliberate (reverse declaration): context first,
    // then EGLSurface, then the IOSurface backing it.
    SharedSurfacePtr sharedSurface_;
    AngleSurfacePtr angleSurface_;
    AngleContextPtr angleContext_;

    std::vector<uint8_t> readback_;
    uint32_t sharedGeneration_ = 0;
    bool zeroCopyBound_ = false;
};

}  // namespace mosaic::android
