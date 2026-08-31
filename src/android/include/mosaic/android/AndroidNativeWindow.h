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

class AndroidNativeWindow {
public:
    AndroidNativeWindow() = default;
    AndroidNativeWindow(const AndroidNativeWindow&) = delete;
    AndroidNativeWindow& operator=(const AndroidNativeWindow&) = delete;

    /// Non-owning path for stack-backed contract tests/tools.
    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidNativeWindowConfig config,
                               AndroidNativeWindow& out);

    /// Production path. Acquired ANativeWindow handles retain this backend until
    /// their final release, preventing session teardown from leaving a dangling
    /// publisher pointer while still allowing WindowServer to reject dead IDs.
    static core::Status create(std::shared_ptr<AndroidPlatformBackend> backend,
                               AndroidNativeWindowConfig config,
                               AndroidNativeWindow& out);

    core::Status setBuffersGeometry(uint32_t width,
                                    uint32_t height,
                                    AndroidNativeWindowFormat format);
    core::Status lock(AndroidNativeWindowBuffer& out);
    core::Status unlockAndPost();
    core::Status cancelLockedBuffer();
    core::Status createGraphicsSurface(AndroidGraphicsAPI api,
                                       AndroidGraphicsSurface& out) const;

    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    AndroidNativeWindowFormat format() const noexcept { return config_.format; }
    bool locked() const noexcept;
    bool ownsBackendLifetime() const noexcept { return backendOwner_ != nullptr; }

private:
    static core::Status createInternal(AndroidPlatformBackend& backend,
                                       std::shared_ptr<AndroidPlatformBackend> owner,
                                       AndroidNativeWindowConfig config,
                                       AndroidNativeWindow& out);
    static bool validFormat(AndroidNativeWindowFormat format) noexcept;
    core::Status ensureStagingLocked();

    std::shared_ptr<AndroidPlatformBackend> backendOwner_;
    AndroidPlatformBackend* backend_ = nullptr;
    AndroidNativeWindowConfig config_;
    mutable std::mutex mutex_;
    std::vector<uint8_t> androidPixels_;
    std::vector<uint8_t> bgraPixels_;
    bool locked_ = false;
};

}  // namespace mosaic::android
