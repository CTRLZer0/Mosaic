/*
 * Mosaic — Android SurfaceSlot publication.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: routes Android BGRA frames through Mosaic's existing cross-process
 *         SurfaceSlot transport. Window state remains owned by WindowServer;
 *         this file owns no Android-specific compositor or graphics backend.
 * Changelog:
 * - 2026-08-31: centralize retryable metadata + slot-path announcement.
 * - 2026-08-31: initial SurfaceSlot-first Android frame path.
 */
#include <mosaic/android/AndroidPlatformBackend.h>

#include <mosaic/core/GuestWindowProtocol.h>
#include <mosaic/core/SurfaceSlot.h>

#include <filesystem>
#include <string>

namespace mosaic::android {
namespace {

namespace fs = std::filesystem;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status transportStatus(process::ProcessIOStatus status,
                             std::string_view operation) {
    switch (status) {
        case process::ProcessIOStatus::Accepted:
            return core::Status::ok();
        case process::ProcessIOStatus::WouldBlock:
            return core::Status::error(core::StatusCode::InternalError,
                                       std::string(operation) + " is backpressured");
        case process::ProcessIOStatus::Closed:
            return core::Status::error(core::StatusCode::InternalError,
                                       std::string(operation) + " transport is closed");
        case process::ProcessIOStatus::Invalid:
            return invalid(std::string(operation) + " is invalid");
    }
    return core::Status::error(core::StatusCode::InternalError,
                               "unknown SurfaceSlot transport status");
}

bool safeProtocolPath(const fs::path& path) {
    const std::string value = path.string();
    return path.is_absolute() && !value.empty() &&
           value.find('\0') == std::string::npos &&
           value.find('\n') == std::string::npos &&
           value.find('\r') == std::string::npos;
}

fs::path slotRoot(const MosaicAndroidBackendConfig& config,
                  const process::ApplicationContainer& container) {
    if (!config.surfaceSlotRoot.empty()) return fs::path(config.surfaceSlotRoot);
    return fs::path(container.layout().temporary) / "surfaces";
}

}  // namespace

core::Status MosaicAndroidBackend::flushWindowPresentation(AndroidWindowID windowID,
                                                            std::string_view inputKey,
                                                            uint32_t screenWidth,
                                                            uint32_t screenHeight,
                                                            bool alive) {
    if (config_.transport == nullptr || windowServer_ == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android presentation transport is unavailable");
    }
    if (!core::isGuestWindowProtocolToken(inputKey) || windowID == 0 ||
        screenWidth == 0 || screenHeight == 0 ||
        screenWidth > core::kGuestWindowMaximumExtent ||
        screenHeight > core::kGuestWindowMaximumExtent) {
        return invalid("Android presentation metadata is invalid");
    }

    AndroidWindowSurface metadata;
    metadata.inputKey.assign(inputKey);
    metadata.windowID = windowID;
    metadata.screenWidth = screenWidth;
    metadata.screenHeight = screenHeight;
    metadata.alive = alive;

    auto slot = surfaceSlots_.find(windowID);
    if (alive && slot != surfaceSlots_.end() && slot->second.file.valid()) {
        metadata.surfaceWidth = slot->second.width;
        metadata.surfaceHeight = slot->second.height;
    }

    auto status = transportStatus(
        publishWindowSurface(metadata),
        alive ? "Android window metadata publication"
              : "Android window tombstone publication");
    if (!status || !alive || slot == surfaceSlots_.end() ||
        !slot->second.file.valid() || slot->second.announced) {
        return status;
    }

    std::string marker = "__MOSAIC_SURFACE__";
    marker.append(slot->second.file.path().string());
    marker.push_back('\n');
    status = transportStatus(
        config_.transport->writeOutput(process::ProcessStream::Stdout, marker),
        "Android SurfaceSlot path publication");
    if (!status) return status;
    slot->second.announced = true;
    return core::Status::ok();
}

core::Status MosaicAndroidBackend::publishWindowBGRA(AndroidWindowID windowID,
                                                     std::span<const uint8_t> pixels,
                                                     uint32_t width,
                                                     uint32_t height,
                                                     uint32_t sourceStride,
                                                     std::string_view inputKey,
                                                     uint32_t screenWidth,
                                                     uint32_t screenHeight) {
    if (config_.transport == nullptr || windowServer_ == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android SurfaceSlot transport is unavailable");
    }
    if (!core::isGuestWindowProtocolToken(inputKey) || windowID == 0 ||
        width == 0 || height == 0 || width > 8192u || height > 8192u ||
        screenWidth == 0 || screenHeight == 0 ||
        screenWidth > core::kGuestWindowMaximumExtent ||
        screenHeight > core::kGuestWindowMaximumExtent) {
        return invalid("Android SurfaceSlot frame metadata is invalid");
    }
    if (!windowServer_->window(windowID).has_value()) {
        return invalid("Android SurfaceSlot window is absent from Mosaic WindowServer");
    }

    const fs::path root = slotRoot(config_, container_).lexically_normal();
    if (!safeProtocolPath(root)) {
        return invalid("Android SurfaceSlot root is not a protocol-safe absolute path");
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android SurfaceSlot root could not be created");
    }
    const auto rootState = fs::symlink_status(root, ec);
    if (ec || !fs::is_directory(rootState) || fs::is_symlink(rootState)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android SurfaceSlot root must be a real directory");
    }

    SurfaceSlotRecord& record = surfaceSlots_[windowID];
    const bool firstMapping = !record.file.valid();
    const bool dimensionsChanged = !firstMapping &&
        (record.width != width || record.height != height);

    if (firstMapping) {
        const std::string filename = std::string(inputKey) + "-" +
                                     std::to_string(windowID) + ".bgra";
        auto status = record.file.open(root / filename, windowID, width, height);
        if (!status) {
            surfaceSlots_.erase(windowID);
            return status;
        }
        record.width = width;
        record.height = height;
        record.announced = false;
    } else if (dimensionsChanged) {
        auto status = record.file.resize(width, height);
        if (!status) return status;
        record.width = width;
        record.height = height;
        record.announced = false;
    }

    auto status = record.file.publishBGRA(pixels, sourceStride);
    if (!status) return status;

    // Steady-state frames stop here: generation is the synchronization signal.
    // Only first mapping/remap needs a host protocol announcement.
    if (record.announced) return core::Status::ok();
    return flushWindowPresentation(windowID, inputKey, screenWidth, screenHeight, true);
}

}  // namespace mosaic::android
