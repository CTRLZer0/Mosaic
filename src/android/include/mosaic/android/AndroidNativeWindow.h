/*
 * Mosaic — Android native window adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: minimal ANativeWindow semantic model over an existing Mosaic
 *         WindowServer identity. CPU lock/post uses SurfaceSlot; GPU clients
 *         obtain AndroidGraphicsSurface and therefore reuse ANGLE/MoltenVK.
 * AOSP references:
 * - frameworks/native/libs/nativewindow/include/system/window.h
 * - frameworks/native/libs/nativewindow/ANativeWindow.cpp
 * Changelog:
 * - 2026-09-01: add one-lock metadata snapshots for resize-sensitive WSI callers.
 * - 2026-09-01: synchronize native-window metadata snapshots with geometry changes.
 * - 2026-08-31: expose drawable-only graphics creation for EGL WSI.
 * - 2026-08-31: retain production platform backend across acquired NDK handles.
 * - 2026-08-31: initial WindowServer/SurfaceSlot-backed native window contract.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/AndroidGraphicsSurface.h>
#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidNativeWindowFormat : int32_t {
    RGBA8888 = 1,
    RGBX8888 = 2,
};

struct AndroidNativeWindowConfig {
    AndroidWindowID windowID = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    AndroidNativeWindowFormat format = AndroidNativeWindowFormat::RGBA8888;
    std::string inputKey;
};

struct AndroidNativeWindowBuffer {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    AndroidNativeWindowFormat format = AndroidNativeWindowFormat::RGBA8888;
    void* bits = nullptr;
};

/// One-lock identity/geometry snapshot for WSI and other resize-sensitive code.
/// screen/input metadata intentionally stays private because callers that need
/// the full configuration already build graphics targets under the same mutex.
struct AndroidNativeWindowSnapshot {
    AndroidWindowID windowID = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    AndroidNativeWindowFormat format = AndroidNativeWindowFormat::RGBA8888;
};

class AndroidNativeWindow {
public:
    AndroidNativeWindow() = default;
    AndroidNativeWindow(const AndroidNativeWindow&) = delete;
    AndroidNativeWindow& operator=(const AndroidNativeWindow&) = delete;

    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidNativeWindowConfig config,
                               AndroidNativeWindow& out);
    static core::Status create(std::shared_ptr<AndroidPlatformBackend> backend,
                               AndroidNativeWindowConfig config,
                               AndroidNativeWindow& out);

    core::Status setBuffersGeometry(uint32_t width,
                                    uint32_t height,
                                    AndroidNativeWindowFormat format);
    core::Status lock(AndroidNativeWindowBuffer& out);
    core::Status unlockAndPost();
    core::Status cancelLockedBuffer();

    /// Convenience GPU target with its own default GLES context when relevant.
    core::Status createGraphicsSurface(AndroidGraphicsAPI api,
                                       AndroidGraphicsSurface& out) const;

    /// WSI target with drawable/presentation state only. EGL/Vulkan owns its
    /// independent context/device objects and binds them to this same WindowID.
    core::Status createGraphicsDrawable(AndroidGraphicsAPI api,
                                        AndroidGraphicsSurface& out) const;

    /// Returns identity and drawable geometry from one synchronized read.
    AndroidNativeWindowSnapshot snapshot() const noexcept;

    /// Metadata reads are synchronized with setBuffersGeometry/createInternal.
    AndroidWindowID windowID() const noexcept;
    uint32_t width() const noexcept;
    uint32_t height() const noexcept;
    AndroidNativeWindowFormat format() const noexcept;
    bool locked() const noexcept;
    bool ownsBackendLifetime() const noexcept;

private:
    static core::Status createInternal(AndroidPlatformBackend& backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       AndroidNativeWindowConfig config,
                                       AndroidNativeWindow& out);
    static bool validFormat(AndroidNativeWindowFormat format) noexcept;
    core::Status ensureStagingLocked();
    core::Status makeGraphicsTarget(AndroidGraphicsAPI api,
                                    bool drawableOnly,
                                    AndroidGraphicsSurface& out) const;

    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    AndroidNativeWindowConfig config_;
    mutable std::mutex mutex_;
    std::vector<uint8_t> androidPixels_;
    std::vector<uint8_t> bgraPixels_;
    bool locked_ = false;
};

}  // namespace mosaic::android
