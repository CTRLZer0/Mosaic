/*
 * Mosaic — unified libandroid.so ABI contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolves and invokes guest-facing ANativeWindow functions against a
 *         real Mosaic AndroidNativeWindow, and verifies asset functions share
 *         the same libandroid.so semantic router.
 */
#include <mosaic/android/AndroidAssetABI.h>
#include <mosaic/android/AndroidLibAndroidABI.h>
#include <mosaic/android/AndroidNativeWindow.h>
#include <mosaic/android/AndroidNativeWindowABI.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
        bool,
        mosaic::android::AndroidGraphicsSelection& out) const override {
        out = {};
        switch (api) {
            case mosaic::android::AndroidGraphicsAPI::PlatformUI:
                out.mosaicBackend = MOSAICGraphicsBackendNativeMetal;
                break;
            case mosaic::android::AndroidGraphicsAPI::OpenGLES:
                out.mosaicBackend = MOSAICGraphicsBackendANGLE;
                break;
            case mosaic::android::AndroidGraphicsAPI::Vulkan:
                out.mosaicBackend = MOSAICGraphicsBackendMoltenVK;
                break;
            case mosaic::android::AndroidGraphicsAPI::Raster:
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::Unsupported, "unsupported");
        }
        out.hardwareAccelerated = true;
        out.metalBacked = true;
        return mosaic::core::Status::ok();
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

    bool routeWindowInput(
        const mosaic::input::InputEvent& event,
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
        std::string_view,
        uint32_t,
        uint32_t) override {
        if (!server.window(windowID).has_value()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound, "window missing");
        }
        lastWindow = windowID;
        lastPixels.assign(pixels.begin(), pixels.end());
        lastWidth = width;
        lastHeight = height;
        lastStride = sourceStride;
        ++posts;
        return mosaic::core::Status::ok();
    }

    mosaic::windowserver::WindowServer server;
    mosaic::android::AndroidWindowID lastWindow = 0;
    std::vector<uint8_t> lastPixels;
    uint32_t lastWidth = 0;
    uint32_t lastHeight = 0;
    uint32_t lastStride = 0;
    uint32_t posts = 0;
};

template <typename Function>
Function resolved(std::string_view symbol) {
    void* address = mosaic::android::resolveAndroidLibAndroidSymbol(symbol);
    Function function = nullptr;
    static_assert(sizeof(function) == sizeof(address));
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    require(isAndroidLibAndroidLibrary("libandroid.so") &&
                !isAndroidLibAndroidLibrary("libandroid.so.1") &&
                !isAndroidLibAndroidLibrary("libEGL.so"),
            "libandroid router captures only the Android NDK library identity");
    require(isAndroidLibAndroidSymbol("AAsset_read") &&
                isAndroidLibAndroidSymbol("ANativeWindow_lock") &&
                !isAndroidLibAndroidSymbol("ANativeWindow_fromSurface") &&
                !isAndroidLibAndroidSymbol("eglSwapBuffers"),
            "libandroid router exposes only implemented asset/native-window semantics");
    require(resolveAndroidLibAndroidSymbol("AAsset_read") ==
                resolveAndroidAssetSymbol("AAsset_read"),
            "asset calls terminate in the existing AndroidAssetABI implementation");
    require(resolveAndroidLibAndroidSymbol("ANativeWindow_fromSurface") == nullptr &&
                resolveAndroidLibAndroidSymbol(
                    std::string_view{"ANativeWindow_lock\0escape", 25}) == nullptr,
            "JNI-dependent and embedded-NUL libandroid symbols fail closed");

    RecordingBackend backend;
    const AndroidWindowID windowID = backend.createWindow("NDK", {0, 0, 320, 240});
    require(windowID != 0, "test creates one authoritative Mosaic WindowServer identity");

    auto window = std::make_shared<AndroidNativeWindow>();
    AndroidNativeWindowConfig config;
    config.windowID = windowID;
    config.width = 4;
    config.height = 2;
    config.screenWidth = 320;
    config.screenHeight = 240;
    config.format = AndroidNativeWindowFormat::RGBA8888;
    config.inputKey = "libandroid-abi";
    require(static_cast<bool>(AndroidNativeWindow::create(backend, config, *window)),
            "semantic native window attaches to the existing WindowServer identity");

    AndroidNativeWindowRef* ref = androidNativeWindowRetain(window);
    require(ref != nullptr && androidNativeWindowIsValid(ref),
            "internal retained-handle constructor registers one live ANativeWindow ref");

    using Acquire = void (*)(AndroidNativeWindowRef*);
    using Release = void (*)(AndroidNativeWindowRef*);
    using GetInt = int32_t (*)(AndroidNativeWindowRef*);
    using SetGeometry = int32_t (*)(AndroidNativeWindowRef*, int32_t, int32_t, int32_t);
    using Lock = int32_t (*)(AndroidNativeWindowRef*, AndroidNativeWindowABIBuffer*, AndroidNativeRect*);
    using Unlock = int32_t (*)(AndroidNativeWindowRef*);

    const auto acquire = resolved<Acquire>("ANativeWindow_acquire");
    const auto release = resolved<Release>("ANativeWindow_release");
    const auto getWidth = resolved<GetInt>("ANativeWindow_getWidth");
    const auto getHeight = resolved<GetInt>("ANativeWindow_getHeight");
    const auto getFormat = resolved<GetInt>("ANativeWindow_getFormat");
    const auto setGeometry = resolved<SetGeometry>("ANativeWindow_setBuffersGeometry");
    const auto lock = resolved<Lock>("ANativeWindow_lock");
    const auto unlock = resolved<Unlock>("ANativeWindow_unlockAndPost");
    require(acquire && release && getWidth && getHeight && getFormat && setGeometry && lock && unlock,
            "all supported guest ANativeWindow entry points resolve through libandroid.so");

    require(getWidth(ref) == 4 && getHeight(ref) == 2 &&
                getFormat(ref) == static_cast<int32_t>(AndroidNativeWindowFormat::RGBA8888),
            "guest getters expose synchronized semantic window geometry");

    acquire(ref);
    release(ref);
    require(androidNativeWindowIsValid(ref),
            "guest acquire/release pair preserves the original retained reference");

    require(setGeometry(ref, 0, 0, 0) == 0 &&
                getWidth(ref) == 4 && getHeight(ref) == 2 &&
                getFormat(ref) == static_cast<int32_t>(AndroidNativeWindowFormat::RGBA8888),
            "zero geometry arguments preserve the authoritative current values");
    require(setGeometry(ref, 3, 2,
                        static_cast<int32_t>(AndroidNativeWindowFormat::RGBX8888)) == 0 &&
                getWidth(ref) == 3 && getHeight(ref) == 2 &&
                getFormat(ref) == static_cast<int32_t>(AndroidNativeWindowFormat::RGBX8888),
            "guest setBuffersGeometry updates one semantic drawable geometry");
    require(setGeometry(ref, -1, 2,
                        static_cast<int32_t>(AndroidNativeWindowFormat::RGBX8888)) == -22,
            "negative geometry fails with EINVAL-style status");

    AndroidNativeWindowABIBuffer buffer{};
    AndroidNativeRect dirty{1, 1, 2, 2};
    require(lock(ref, &buffer, &dirty) == 0 && buffer.width == 3 && buffer.height == 2 &&
                buffer.stride == 3 &&
                buffer.format == static_cast<int32_t>(AndroidNativeWindowFormat::RGBX8888) &&
                buffer.bits != nullptr,
            "ANativeWindow_lock fills the NDK-compatible buffer prefix");
    require(std::all_of(std::begin(buffer.reserved), std::end(buffer.reserved),
                        [](uint32_t value) { return value == 0; }),
            "ANativeWindow_Buffer reserved ABI words remain zeroed");
    require(dirty.left == 0 && dirty.top == 0 && dirty.right == 3 && dirty.bottom == 2,
            "lock expands dirty bounds to the full bounded Mosaic buffer");
    require(setGeometry(ref, 4, 2,
                        static_cast<int32_t>(AndroidNativeWindowFormat::RGBA8888)) == -22,
            "geometry mutation fails while the native producer owns the buffer");

    auto* pixels = static_cast<uint8_t*>(buffer.bits);
    for (size_t offset = 0; offset < 3u * 2u * 4u; offset += 4u) {
        pixels[offset + 0] = 1;
        pixels[offset + 1] = 2;
        pixels[offset + 2] = 3;
        pixels[offset + 3] = 7;
    }
    require(unlock(ref) == 0 && backend.posts == 1 && backend.lastWindow == windowID &&
                backend.lastWidth == 3 && backend.lastHeight == 2 && backend.lastStride == 12,
            "unlockAndPost reaches the existing Mosaic presentation backend");
    require(backend.lastPixels.size() == 24 && backend.lastPixels[0] == 3 &&
                backend.lastPixels[1] == 2 && backend.lastPixels[2] == 1 &&
                backend.lastPixels[3] == 255,
            "RGBX guest pixels are normalized to opaque BGRA through the shared path");

    AndroidNativeWindowABIBuffer invalidBuffer{};
    require(lock(nullptr, &invalidBuffer, nullptr) == -22 &&
                unlock(nullptr) == -22 && getWidth(nullptr) == 0,
            "null guest ANativeWindow handles fail closed without touching backend state");

    release(ref);
    require(!androidNativeWindowIsValid(ref),
            "final guest release unregisters the opaque handle while shared window ownership remains explicit");
    require(window->windowID() == windowID,
            "opaque ANativeWindow teardown does not destroy the underlying WindowServer identity");

    return 0;
}
