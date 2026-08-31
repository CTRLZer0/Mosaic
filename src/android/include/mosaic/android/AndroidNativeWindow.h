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
 * - 2026-08-31: initial WindowServer/SurfaceSlot-backed native window contract.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/AndroidGraphicsSurface.h>
#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

/// Android's common 32-bit CPU window formats. Values intentionally match the
/// platform/native-window ABI so the later C facade does not need translation.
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
    uint32_t stride = 0;  // pixels, matching ANativeWindow_Buffer
    AndroidNativeWindowFormat format = AndroidNativeWindowFormat::RGBA8888;
    void* bits = nullptr;
};

/// This is deliberately not SurfaceFlinger or BufferQueue. The authoritative
/// top-level identity already exists in Mosaic WindowServer. A CPU producer is
/// given one bounded staging buffer; unlockAndPost converts Android RGBA/RGBX to
/// Mosaic's BGRA SurfaceSlot contract. GPU producers use createGraphicsSurface.
class AndroidNativeWindow {
public:
    AndroidNativeWindow() = default;
    AndroidNativeWindow(const AndroidNativeWindow&) = delete;
    AndroidNativeWindow& operator=(const AndroidNativeWindow&) = delete;

    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidNativeWindowConfig config,
                               AndroidNativeWindow& out);

    core::Status setBuffersGeometry(uint32_t width,
                                    uint32_t height,
                                    AndroidNativeWindowFormat format);

    core::Status lock(AndroidNativeWindowBuffer& out);
    core::Status unlockAndPost();
    core::Status cancelLockedBuffer();

    /// Creates a provider-backed GPU target on this same WindowServer window.
    /// No native-window implementation is duplicated for EGL/Vulkan.
    core::Status createGraphicsSurface(AndroidGraphicsAPI api,
                                       AndroidGraphicsSurface& out) const;

    AndroidWindowID windowID() const noexcept { return config_.windowID; }
    uint32_t width() const noexcept { return config_.width; }
    uint32_t height() const noexcept { return config_.height; }
    AndroidNativeWindowFormat format() const noexcept { return config_.format; }
    bool locked() const noexcept;

private:
    static bool validFormat(AndroidNativeWindowFormat format) noexcept;
    core::Status ensureStagingLocked();

    AndroidPlatformBackend* backend_ = nullptr;
    AndroidNativeWindowConfig config_;
    mutable std::mutex mutex_;
    std::vector<uint8_t> androidPixels_;
    std::vector<uint8_t> bgraPixels_;
    bool locked_ = false;
};

}  // namespace mosaic::android
