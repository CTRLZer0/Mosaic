/*
 * Mosaic — Android runtime SurfaceSlot presentation adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes the launcher Activity's existing SurfaceSlot path at runtime
 *         session level without introducing a second graphics transport.
 * Changelog:
 * - 2026-08-31: initial launcher BGRA adapter.
 */
#include <mosaic/android/AndroidRuntimeSession.h>

namespace mosaic::android {

core::Status AndroidRuntimeSession::presentLauncherBGRA(std::span<const uint8_t> pixels,
                                                        uint32_t width,
                                                        uint32_t height,
                                                        uint32_t sourceStride) {
    if (!launcherCreated_) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android launcher window has not been created");
    }
    return launcher_.presentBGRA(pixels, width, height, sourceStride);
}

}  // namespace mosaic::android
