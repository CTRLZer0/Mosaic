/*
 * Mosaic — Android Activity SurfaceSlot adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: thin Activity-level adapter onto MosaicAndroidBackend SurfaceSlot
 *         publication. No rendering, mmap or window logic is duplicated here.
 * Changelog:
 * - 2026-08-31: initial Activity BGRA publication path.
 */
#include <mosaic/android/AndroidActivityWindow.h>

namespace mosaic::android {

core::Status AndroidActivityWindowSession::presentBGRA(std::span<const uint8_t> pixels,
                                                       uint32_t width,
                                                       uint32_t height,
                                                       uint32_t sourceStride) {
    if (!valid()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android Activity SurfaceSlot requires an active window");
    }
    auto status = backend_->publishWindowBGRA(windowID_, pixels, width, height, sourceStride,
                                              config_.inputKey,
                                              config_.screenWidth,
                                              config_.screenHeight);
    presentationDirty_ = !status;
    return status;
}

}  // namespace mosaic::android
