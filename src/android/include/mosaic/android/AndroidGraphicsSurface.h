/*
 * Mosaic — Android graphics surface adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds Android SurfaceView-style rendering to Mosaic's existing
 *         WindowServer, graphics-provider and SurfaceSlot infrastructure.
 *         It owns no EGL/Vulkan loader and no runtime-specific compositor.
 * Changelog:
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

/// Stable graphics target for one Android top-level window.
///
/// PlatformUI uses Mosaic NativeMetal. OpenGLES owns only an opaque context
/// from mosaic::graphics::AngleProvider (ANGLE -> Metal). Vulkan entry points
/// are resolved from the already staged MoltenVK backend through
/// GraphicsBackendC. All cross-runner presentation uses SurfaceSlot through
/// AndroidPlatformBackend; this class never creates a second compositor.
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

    core::Status resize(uint32_t width, uint32_t height);

    /// GLES only. Context creation/current-state is delegated entirely to the
    /// generic Mosaic ANGLE provider shared with AppKit/FreeCAD.
    core::Status makeCurrent();
    core::Status clearCurrent();

    /// Resolves a guest graphics symbol from the selected existing provider.
    /// GLES uses AngleProvider; Vulkan uses GraphicsBackendC/MoltenVK.
    void* resolveSymbol(std::string_view symbol) const noexcept;

    /// Publishes an already-rasterized BGRA frame through the generic Mosaic
    /// SurfaceSlot path. PlatformUI renderers use this directly.
    core::Status presentBGRA(std::span<const uint8_t> pixels,
                             uint32_t sourceStride);

    /// Transitional GLES present path: rendering itself stays hardware
    /// accelerated in ANGLE/Metal; the completed pbuffer is read once into the
    /// existing cross-process SurfaceSlot because IOSurfaceLookup cannot cross
    /// the iPadOS runner-extension boundary. No per-frame stdout transport is
    /// involved. A future shared-memory Metal blit can replace only this copy.
    core::Status presentGLESFrame();

    AndroidGraphicsAPI api() const noexcept { return config_.api; }
    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    const AndroidGraphicsSelection& selection() const noexcept { return selection_; }
    bool hasGLESContext() const noexcept { return angleContext_ != nullptr; }

private:
    struct AngleContextDeleter {
        void operator()(MOSAICAngleContext* context) const noexcept {
            if (context != nullptr) (void)MOSAICAngleContextDestroy(context);
        }
    };

    using AngleContextPtr = std::unique_ptr<MOSAICAngleContext, AngleContextDeleter>;

    AndroidPlatformBackend* backend_ = nullptr;
    AndroidGraphicsSurfaceConfig config_;
    AndroidGraphicsSelection selection_;
    AngleContextPtr angleContext_;
    std::vector<uint8_t> readback_;
};

}  // namespace mosaic::android
