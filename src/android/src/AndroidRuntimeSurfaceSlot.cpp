/*
 * Mosaic — Android runtime graphics/SurfaceSlot adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: attaches Metal/GLES/Vulkan graphics targets to the launcher Activity's
 *         existing WindowServer identity and publishes through SurfaceSlot.
 *         No graphics provider, frame transport or window model is duplicated.
 * Changelog:
 * - 2026-08-31: route launcher UI through AndroidGraphicsSurface/NativeMetal.
 * - 2026-08-31: initial launcher BGRA adapter.
 */
#include <mosaic/android/AndroidRuntimeSession.h>

#include <memory>
#include <utility>

namespace mosaic::android {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status AndroidRuntimeSession::configureLauncherGraphics(AndroidGraphicsAPI api,
                                                              uint32_t pixelWidth,
                                                              uint32_t pixelHeight) {
    if (!launcherCreated_ || backend_ == nullptr ||
        state_ == AndroidRuntimeSessionState::Terminated ||
        launcher_.retirementPending()) {
        return invalid("Android launcher graphics require an active WindowServer window");
    }
    if (pixelWidth == 0 || pixelHeight == 0) {
        return invalid("Android launcher graphics dimensions must be non-zero");
    }

    if (launcherGraphics_ != nullptr && launcherGraphics_->api() == api &&
        launcherGraphics_->windowID() == launcher_.windowID()) {
        return launcherGraphics_->resize(pixelWidth, pixelHeight);
    }

    AndroidGraphicsSurfaceConfig graphicsConfig;
    graphicsConfig.api = api;
    graphicsConfig.windowID = launcher_.windowID();
    graphicsConfig.width = pixelWidth;
    graphicsConfig.height = pixelHeight;
    graphicsConfig.screenWidth = config_.screenWidth;
    graphicsConfig.screenHeight = config_.screenHeight;
    graphicsConfig.inputKey = config_.inputKey;

    auto graphics = std::make_unique<AndroidGraphicsSurface>();
    auto status = AndroidGraphicsSurface::create(*backend_, std::move(graphicsConfig), *graphics);
    if (!status) return status;

    launcherGraphics_ = std::move(graphics);
    return core::Status::ok();
}

core::Status AndroidRuntimeSession::presentLauncherBGRA(std::span<const uint8_t> pixels,
                                                        uint32_t width,
                                                        uint32_t height,
                                                        uint32_t sourceStride) {
    if (!launcherCreated_) {
        return invalid("Android launcher window has not been created");
    }

    // Framework-owned Android UI is rendered through Mosaic NativeMetal. The
    // graphics target remains attached to the launcher's existing WindowID and
    // publishes pixels only through SurfaceSlot.
    if (launcherGraphics_ == nullptr ||
        launcherGraphics_->api() != AndroidGraphicsAPI::PlatformUI ||
        launcherGraphics_->width() != width || launcherGraphics_->height() != height) {
        auto status = configureLauncherGraphics(AndroidGraphicsAPI::PlatformUI,
                                                width, height);
        if (!status) return status;
    }

    return launcherGraphics_->presentBGRA(pixels, sourceStride);
}

}  // namespace mosaic::android
