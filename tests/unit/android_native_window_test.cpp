/*
 * Mosaic — Android native window contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies ANativeWindow-style CPU lock/post and GPU surface creation
 *         preserve one Mosaic WindowServer identity and SurfaceSlot publisher.
 * Changelog:
 * - 2026-09-01: verify resize-sensitive metadata snapshots cannot tear.
 * - 2026-08-31: initial lock/post/cancel/geometry/GPU routing contracts.
 */
#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <mosaic/android/AndroidNativeWindow.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include "TestSupport.h"

namespace {

class RecordingBackend final : public mosaic::android::AndroidPlatformBackend {
public:
    mosaic::core::Status resolvePath(std::string_view,
                                     mosaic::process::SandboxAccess,
                                     std::string&) const override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }
    mosaic::process::ProcessIOStatus writeLog(mosaic::android::AndroidLogPriority,
                                               std::string_view,
                                               std::string_view) override {
        return mosaic::process::ProcessIOStatus::Accepted;
    }
    std::vector<mosaic::process::ProcessSignal> takeSignals(size_t) override { return {}; }

    mosaic::core::Status selectGraphicsBackend(
        mosaic::android::AndroidGraphicsAPI api,
        bool presentation,
        mosaic::android::AndroidGraphicsSelection& out) const override {
        require(!presentation, "native-window GPU surfaces use SurfaceSlot presentation");
        out = {};
        switch (api) {
            case mosaic::android::AndroidGraphicsAPI::PlatformUI:
                out.mosaicBackend = MOSAICGraphicsBackendNativeMetal;
                out.backendName = "metal";
                out.hardwareAccelerated = true;
                out.metalBacked = true;
                return mosaic::core::Status::ok();
            case mosaic::android::AndroidGraphicsAPI::OpenGLES:
                out.mosaicBackend = MOSAICGraphicsBackendANGLE;
                out.backendName = "angle-metal";
                out.hardwareAccelerated = true;
                out.metalBacked = true;
                return mosaic::core::Status::ok();
            case mosaic::android::AndroidGraphicsAPI::Vulkan:
                out.mosaicBackend = MOSAICGraphicsBackendMoltenVK;
                out.backendName = "moltenvk-metal";
                out.hardwareAccelerated = true;
                out.metalBacked = true;
                return mosaic::core::Status::ok();
            case mosaic::android::AndroidGraphicsAPI::Raster:
                break;
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unsupported");
    }

    mosaic::android::AndroidWindowID createWindow(
        std::string title,
        mosaic::windowserver::WindowFrame frame) override {
        return server.createWindow(std::move(title), frame);
    }
    mosaic::core::Status mutateWindow(
        mosaic::android::AndroidWindowID id,
        mosaic::windowserver::WindowMutation mutation) override {
        return server.mutateWindow(id, std::move(mutation));
    }
    mosaic::core::Status destroyWindow(mosaic::android::AndroidWindowID id) override {
        return server.destroyWindow(id);
    }
    mosaic::windowserver::WindowSnapshot windowSnapshot() const override { return server.snapshot(); }
    bool routeWindowInput(const mosaic::input::InputEvent& event,
                          const mosaic::android::AndroidWindowInputHandler& handler) const override {
        return server.routeInput(event, handler);
    }
    mosaic::process::ProcessIOStatus publishWindowSurface(
        const mosaic::android::AndroidWindowSurface&) override {
        return mosaic::process::ProcessIOStatus::Accepted;
    }
    mosaic::core::Status publishWindowBGRA(
        mosaic::android::AndroidWindowID windowID,
        std::span<const uint8_t> pixels,
        uint32_t width,
        uint32_t height,
        uint32_t sourceStride,
        std::string_view inputKey,
        uint32_t screenWidth,
        uint32_t screenHeight) override {
        require(server.window(windowID).has_value(),
                "native-window post reaches an existing WindowServer identity");
        lastWindow = windowID;
        lastPixels.assign(pixels.begin(), pixels.end());
        lastWidth = width;
        lastHeight = height;
        lastStride = sourceStride;
        lastInputKey.assign(inputKey);
        lastScreenWidth = screenWidth;
        lastScreenHeight = screenHeight;
        ++posts;
        return mosaic::core::Status::ok();
    }

    mosaic::windowserver::WindowServer server;
    mosaic::android::AndroidWindowID lastWindow = 0;
    std::vector<uint8_t> lastPixels;
    uint32_t lastWidth = 0;
    uint32_t lastHeight = 0;
    uint32_t lastStride = 0;
    uint32_t lastScreenWidth = 0;
    uint32_t lastScreenHeight = 0;
    std::string lastInputKey;
    uint32_t posts = 0;
};

mosaic::android::AndroidNativeWindowConfig baseConfig(
    mosaic::android::AndroidWindowID windowID) {
    mosaic::android::AndroidNativeWindowConfig config;
    config.windowID = windowID;
    config.width = 2;
    config.height = 1;
    config.screenWidth = 320;
    config.screenHeight = 240;
    config.format = mosaic::android::AndroidNativeWindowFormat::RGBA8888;
    config.inputKey = "native-window";
    return config;
}

}  // namespace

int main() {
    using namespace mosaic;

    RecordingBackend backend;
    const auto windowID = backend.createWindow("SurfaceView", {0, 0, 320, 240});
    require(windowID != 0, "native-window test starts from a Mosaic WindowServer window");

    android::AndroidNativeWindow nativeWindow;
    require(static_cast<bool>(android::AndroidNativeWindow::create(
                backend, baseConfig(windowID), nativeWindow)),
            "native window attaches to the existing WindowServer identity");
    require(nativeWindow.windowID() == windowID && nativeWindow.width() == 2 &&
                nativeWindow.height() == 1 && !nativeWindow.locked(),
            "native window stores only surface geometry and existing identity");

    const auto initialSnapshot = nativeWindow.snapshot();
    require(initialSnapshot.windowID == windowID && initialSnapshot.width == 2 &&
                initialSnapshot.height == 1 &&
                initialSnapshot.format == android::AndroidNativeWindowFormat::RGBA8888,
            "native-window snapshot returns identity and geometry from one read");

    android::AndroidNativeWindowBuffer buffer;
    require(static_cast<bool>(nativeWindow.lock(buffer)) && nativeWindow.locked() &&
                buffer.width == 2 && buffer.height == 1 && buffer.stride == 2 &&
                buffer.bits != nullptr,
            "ANativeWindow-style lock exposes one bounded RGBA staging buffer");
    android::AndroidNativeWindowBuffer duplicate;
    require(!static_cast<bool>(nativeWindow.lock(duplicate)),
            "native window rejects a second concurrent CPU lock");
    require(!static_cast<bool>(nativeWindow.setBuffersGeometry(
                3, 1, android::AndroidNativeWindowFormat::RGBA8888)),
            "buffer geometry cannot mutate while a producer owns the lock");

    auto* rgba = static_cast<uint8_t*>(buffer.bits);
    const std::array<uint8_t, 8> source = {10, 20, 30, 40, 50, 60, 70, 80};
    std::copy(source.begin(), source.end(), rgba);
    require(static_cast<bool>(nativeWindow.unlockAndPost()) && !nativeWindow.locked(),
            "unlockAndPost consumes the CPU buffer through the backend publisher");
    const std::vector<uint8_t> expectedBGRA = {30, 20, 10, 40, 70, 60, 50, 80};
    require(backend.posts == 1 && backend.lastWindow == windowID &&
                backend.lastPixels == expectedBGRA && backend.lastWidth == 2 &&
                backend.lastHeight == 1 && backend.lastStride == 8 &&
                backend.lastInputKey == "native-window" &&
                backend.lastScreenWidth == 320 && backend.lastScreenHeight == 240,
            "Android RGBA is normalized to the shared Mosaic BGRA SurfaceSlot contract");
    require(!static_cast<bool>(nativeWindow.unlockAndPost()),
            "posting twice without another lock fails closed");

    require(static_cast<bool>(nativeWindow.setBuffersGeometry(
                1, 1, android::AndroidNativeWindowFormat::RGBX8888)),
            "native window accepts bounded geometry/format changes between buffers");
    require(static_cast<bool>(nativeWindow.lock(buffer)),
            "native window can lock the resized RGBX buffer");
    auto* rgbx = static_cast<uint8_t*>(buffer.bits);
    rgbx[0] = 1;
    rgbx[1] = 2;
    rgbx[2] = 3;
    rgbx[3] = 7;
    require(static_cast<bool>(nativeWindow.unlockAndPost()),
            "RGBX buffer posts through the same SurfaceSlot publisher");
    require(backend.posts == 2 && backend.lastPixels == std::vector<uint8_t>({3, 2, 1, 255}),
            "RGBX post forces opaque alpha while converting to BGRA");

    require(static_cast<bool>(nativeWindow.lock(buffer)),
            "native window can acquire another CPU buffer");
    require(static_cast<bool>(nativeWindow.cancelLockedBuffer()) && !nativeWindow.locked(),
            "cancel releases producer ownership without publishing a frame");
    require(backend.posts == 2,
            "cancelled native-window buffer produces no SurfaceSlot frame");
    require(!static_cast<bool>(nativeWindow.cancelLockedBuffer()),
            "cancelling without an active buffer fails closed");

    // Alternate two deliberately asymmetric geometries. A torn read would
    // expose an impossible mixed pair such as 1280x600 or 800x720.
    require(static_cast<bool>(nativeWindow.setBuffersGeometry(
                800, 600, android::AndroidNativeWindowFormat::RGBA8888)),
            "snapshot stress test installs the first geometry");
    std::atomic<bool> stopSnapshots{false};
    std::atomic<bool> invalidSnapshot{false};
    std::thread writer([&] {
        for (uint32_t iteration = 0; iteration < 2000; ++iteration) {
            const bool first = (iteration & 1u) == 0;
            const auto status = nativeWindow.setBuffersGeometry(
                first ? 800u : 1280u,
                first ? 600u : 720u,
                first ? android::AndroidNativeWindowFormat::RGBA8888
                      : android::AndroidNativeWindowFormat::RGBX8888);
            if (!status) {
                invalidSnapshot.store(true, std::memory_order_relaxed);
                break;
            }
        }
        stopSnapshots.store(true, std::memory_order_release);
    });
    while (!stopSnapshots.load(std::memory_order_acquire)) {
        const auto snapshot = nativeWindow.snapshot();
        const bool first = snapshot.width == 800 && snapshot.height == 600 &&
                           snapshot.format == android::AndroidNativeWindowFormat::RGBA8888;
        const bool second = snapshot.width == 1280 && snapshot.height == 720 &&
                            snapshot.format == android::AndroidNativeWindowFormat::RGBX8888;
        if (snapshot.windowID != windowID || (!first && !second)) {
            invalidSnapshot.store(true, std::memory_order_relaxed);
            break;
        }
    }
    writer.join();
    require(!invalidSnapshot.load(std::memory_order_relaxed),
            "one-lock native-window snapshots never tear across concurrent resize writes");

    android::AndroidGraphicsSurface platformSurface;
    require(static_cast<bool>(nativeWindow.createGraphicsSurface(
                android::AndroidGraphicsAPI::PlatformUI, platformSurface)) &&
                platformSurface.windowID() == windowID &&
                platformSurface.selection().mosaicBackend == MOSAICGraphicsBackendNativeMetal,
            "GPU surface reuses the same WindowID and Mosaic NativeMetal provider");

    android::AndroidGraphicsSurface raster;
    require(!static_cast<bool>(nativeWindow.createGraphicsSurface(
                android::AndroidGraphicsAPI::Raster, raster)),
            "native window cannot silently create a parallel CPU graphics renderer");

    android::AndroidNativeWindow missing;
    require(!static_cast<bool>(android::AndroidNativeWindow::create(
                backend, baseConfig(windowID + 1000), missing)),
            "native window cannot attach to an identity absent from WindowServer");

    require(backend.server.snapshot().windows.size() == 1,
            "native window never creates a second logical window");
    return 0;
}
