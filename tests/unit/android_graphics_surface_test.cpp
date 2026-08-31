/*
 * Mosaic — Android graphics surface contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies that Android graphics targets retain Mosaic WindowServer
 *         identity and publish through the existing SurfaceSlot backend path.
 * Changelog:
 * - 2026-08-31: initial PlatformUI/Metal and presentation delegation contracts.
 */
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <mosaic/android/AndroidGraphicsSurface.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include "TestSupport.h"

namespace {

class RecordingBackend final : public mosaic::android::AndroidPlatformBackend {
public:
    mosaic::core::Status resolvePath(std::string_view,
                                     mosaic::process::SandboxAccess,
                                     std::string&) const override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported,
                                           "unused by graphics surface test");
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
        require(!presentation,
                "SurfaceSlot graphics target does not request provider-owned presentation");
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
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported,
                                           "unsupported test graphics API");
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

    mosaic::windowserver::WindowSnapshot windowSnapshot() const override {
        return server.snapshot();
    }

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
        lastWindow = windowID;
        lastPixels.assign(pixels.begin(), pixels.end());
        lastWidth = width;
        lastHeight = height;
        lastStride = sourceStride;
        lastInputKey.assign(inputKey);
        lastScreenWidth = screenWidth;
        lastScreenHeight = screenHeight;
        ++publishCount;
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
    uint32_t publishCount = 0;
};

}  // namespace

int main() {
    using namespace mosaic;

    RecordingBackend backend;
    const auto window = backend.createWindow("MainActivity", {0, 0, 320, 240});
    require(window != 0, "test owns one real Mosaic WindowServer identity");

    android::AndroidGraphicsSurfaceConfig config;
    config.api = android::AndroidGraphicsAPI::PlatformUI;
    config.windowID = window;
    config.width = 2;
    config.height = 2;
    config.screenWidth = 320;
    config.screenHeight = 240;
    config.inputKey = "android-ui";

    android::AndroidGraphicsSurface surface;
    require(static_cast<bool>(android::AndroidGraphicsSurface::create(
                backend, std::move(config), surface)),
            "PlatformUI graphics surface resolves the existing Metal backend");
    require(surface.windowID() == window && surface.width() == 2 && surface.height() == 2 &&
                surface.selection().mosaicBackend == MOSAICGraphicsBackendNativeMetal &&
                surface.selection().hardwareAccelerated && surface.selection().metalBacked,
            "Android graphics surface retains WindowServer identity and Metal selection only");
    require(!surface.hasGLESContext(),
            "PlatformUI does not create a duplicate EGL/OpenGL context");

    const std::array<uint8_t, 16> frame = {
        1, 2, 3, 255, 4, 5, 6, 255,
        7, 8, 9, 255, 10, 11, 12, 255,
    };
    require(static_cast<bool>(surface.presentBGRA(frame, 8)),
            "PlatformUI frame delegates to the backend SurfaceSlot publisher");
    require(backend.publishCount == 1 && backend.lastWindow == window &&
                backend.lastWidth == 2 && backend.lastHeight == 2 && backend.lastStride == 8 &&
                backend.lastInputKey == "android-ui" &&
                backend.lastScreenWidth == 320 && backend.lastScreenHeight == 240 &&
                backend.lastPixels == std::vector<uint8_t>(frame.begin(), frame.end()),
            "graphics surface adds no second frame transport or window identity");

    require(static_cast<bool>(surface.resize(3, 2)) &&
                surface.width() == 3 && surface.height() == 2,
            "PlatformUI resize updates only the graphics target dimensions");
    const std::array<uint8_t, 24> resizedFrame = {
        21, 22, 23, 255, 24, 25, 26, 255, 27, 28, 29, 255,
        30, 31, 32, 255, 33, 34, 35, 255, 36, 37, 38, 255,
    };
    require(static_cast<bool>(surface.presentBGRA(resizedFrame, 12)) &&
                backend.publishCount == 2 && backend.lastWidth == 3 &&
                backend.lastHeight == 2 && backend.lastStride == 12,
            "resized graphics target still terminates in the same backend publisher");

    android::AndroidGraphicsSurfaceConfig missing;
    missing.api = android::AndroidGraphicsAPI::PlatformUI;
    missing.windowID = window + 1000;
    missing.width = 2;
    missing.height = 2;
    missing.screenWidth = 320;
    missing.screenHeight = 240;
    missing.inputKey = "missing";
    android::AndroidGraphicsSurface rejected;
    require(!static_cast<bool>(android::AndroidGraphicsSurface::create(
                backend, std::move(missing), rejected)),
            "graphics target cannot invent a window absent from Mosaic WindowServer");

    android::AndroidGraphicsSurfaceConfig raster;
    raster.api = android::AndroidGraphicsAPI::Raster;
    raster.windowID = window;
    raster.width = 2;
    raster.height = 2;
    raster.screenWidth = 320;
    raster.screenHeight = 240;
    raster.inputKey = "raster";
    require(!static_cast<bool>(android::AndroidGraphicsSurface::create(
                backend, std::move(raster), rejected)),
            "GPU graphics surface does not silently fall back to a CPU Android renderer");

    return 0;
}
