/*
 * Mosaic — Android native window adapter implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: CPU lock/post and GPU-surface creation on an existing Mosaic window.
 *         SurfaceSlot, AngleProvider and MoltenVK remain external owners.
 * Changelog:
 * - 2026-09-01: add one-lock metadata snapshots for resize-sensitive callers.
 * - 2026-09-01: synchronize metadata reads with geometry/recreation writes.
 * - 2026-08-31: add drawable-only WSI target creation for EGL/Vulkan.
 * - 2026-08-31: auto-retain registered production backend for by-reference creation.
 * - 2026-08-31: retain production backend ownership and propagate it to GPU surfaces.
 * - 2026-08-31: initial bounded RGBA/RGBX lock/post and GPU target routing.
 */
#include <mosaic/android/AndroidNativeWindow.h>

#include <mosaic/android/AndroidBackendOwnership.h>
#include <mosaic/core/GuestWindowProtocol.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

namespace mosaic::android {
namespace {
constexpr uint32_t kMaximumExtent = 8192u;
constexpr size_t kMaximumCPUBufferBytes = 128u * 1024u * 1024u;
core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}
bool validExtent(uint32_t width, uint32_t height) noexcept {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}
size_t bufferBytes(uint32_t width, uint32_t height) noexcept {
    if (!validExtent(width, height)) return 0;
    const size_t rowBytes = static_cast<size_t>(width) * 4u;
    if (rowBytes / 4u != width || height > std::numeric_limits<size_t>::max() / rowBytes) return 0;
    const size_t bytes = rowBytes * static_cast<size_t>(height);
    return bytes <= kMaximumCPUBufferBytes ? bytes : 0;
}
bool windowExists(const AndroidPlatformBackend& backend, AndroidWindowID id) {
    const auto snapshot = backend.windowSnapshot();
    return std::any_of(snapshot.windows.begin(), snapshot.windows.end(),
                       [&](const auto& window) { return window.id == id; });
}
}  // namespace

bool AndroidNativeWindow::validFormat(AndroidNativeWindowFormat format) noexcept {
    return format == AndroidNativeWindowFormat::RGBA8888 ||
           format == AndroidNativeWindowFormat::RGBX8888;
}

core::Status AndroidNativeWindow::create(AndroidPlatformBackend& backend,
                                         AndroidNativeWindowConfig config,
                                         AndroidNativeWindow& out) {
    auto owner = retainAndroidBackendOwner(&backend);
    return createInternal(backend, std::move(owner), std::move(config), out);
}

core::Status AndroidNativeWindow::create(std::shared_ptr<AndroidPlatformBackend> backend,
                                         AndroidNativeWindowConfig config,
                                         AndroidNativeWindow& out) {
    if (!backend) return invalid("Android native window backend owner is null");
    AndroidPlatformBackend& reference = *backend;
    return createInternal(reference, std::move(backend), std::move(config), out);
}

core::Status AndroidNativeWindow::createInternal(AndroidPlatformBackend& backend,
                                                 std::shared_ptr<AndroidPlatformBackend> owner,
                                                 AndroidNativeWindowConfig config,
                                                 AndroidNativeWindow& out) {
    if (config.windowID == 0 || !windowExists(backend, config.windowID))
        return invalid("Android native window requires an existing Mosaic WindowServer identity");
    if (!validExtent(config.width, config.height) || !validFormat(config.format) ||
        config.screenWidth == 0 || config.screenHeight == 0 ||
        config.screenWidth > core::kGuestWindowMaximumExtent ||
        config.screenHeight > core::kGuestWindowMaximumExtent ||
        !core::isGuestWindowProtocolToken(config.inputKey) || bufferBytes(config.width, config.height) == 0)
        return invalid("Android native window configuration is invalid or exceeds bounds");

    std::lock_guard<std::mutex> lock(out.mutex_);
    if (out.locked_) return invalid("Android native window cannot be recreated while a buffer is locked");
    out.backendOwner_ = std::move(owner);
    out.backend_ = &backend;
    out.config_ = std::move(config);
    out.androidPixels_.clear();
    out.bgraPixels_.clear();
    return core::Status::ok();
}

core::Status AndroidNativeWindow::setBuffersGeometry(uint32_t width, uint32_t height,
                                                      AndroidNativeWindowFormat format) {
    if (!validExtent(width, height) || !validFormat(format) || bufferBytes(width, height) == 0)
        return invalid("Android native window buffer geometry is invalid");
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_ == nullptr || config_.windowID == 0) return invalid("Android native window is detached");
    if (locked_) return invalid("Android native window geometry cannot change while locked");
    config_.width = width; config_.height = height; config_.format = format;
    androidPixels_.clear(); bgraPixels_.clear();
    return core::Status::ok();
}

core::Status AndroidNativeWindow::ensureStagingLocked() {
    const size_t bytes = bufferBytes(config_.width, config_.height);
    if (bytes == 0) return invalid("Android native window staging buffer exceeds bounds");
    if (androidPixels_.size() != bytes) androidPixels_.assign(bytes, 0);
    if (bgraPixels_.size() != bytes) bgraPixels_.resize(bytes);
    return core::Status::ok();
}

core::Status AndroidNativeWindow::lock(AndroidNativeWindowBuffer& out) {
    out = {};
    std::lock_guard<std::mutex> lockGuard(mutex_);
    if (backend_ == nullptr || config_.windowID == 0) return invalid("Android native window is detached");
    if (locked_) return invalid("Android native window buffer is already locked");
    auto status = ensureStagingLocked();
    if (!status) return status;
    locked_ = true;
    out.width = config_.width; out.height = config_.height; out.stride = config_.width;
    out.format = config_.format; out.bits = androidPixels_.data();
    return core::Status::ok();
}

core::Status AndroidNativeWindow::unlockAndPost() {
    std::unique_lock<std::mutex> lockGuard(mutex_);
    if (!locked_ || backend_ == nullptr || config_.windowID == 0)
        return invalid("Android native window unlock/post requires a locked buffer");
    auto status = ensureStagingLocked();
    if (!status) { locked_ = false; return status; }
    const bool forceOpaque = config_.format == AndroidNativeWindowFormat::RGBX8888;
    for (size_t index = 0; index < androidPixels_.size(); index += 4u) {
        bgraPixels_[index] = androidPixels_[index + 2u];
        bgraPixels_[index + 1u] = androidPixels_[index + 1u];
        bgraPixels_[index + 2u] = androidPixels_[index];
        bgraPixels_[index + 3u] = forceOpaque ? 255u : androidPixels_[index + 3u];
    }
    status = backend_->publishWindowBGRA(config_.windowID,
        std::span<const uint8_t>(bgraPixels_.data(), bgraPixels_.size()),
        config_.width, config_.height, config_.width * 4u,
        config_.inputKey, config_.screenWidth, config_.screenHeight);
    locked_ = false;
    return status;
}

core::Status AndroidNativeWindow::cancelLockedBuffer() {
    std::lock_guard<std::mutex> lockGuard(mutex_);
    if (!locked_) return invalid("Android native window has no locked buffer to cancel");
    locked_ = false;
    return core::Status::ok();
}

core::Status AndroidNativeWindow::makeGraphicsTarget(AndroidGraphicsAPI api,
                                                     bool drawableOnly,
                                                     AndroidGraphicsSurface& out) const {
    AndroidPlatformBackend* backend = nullptr;
    std::shared_ptr<AndroidPlatformBackend> owner;
    AndroidNativeWindowConfig config;
    {
        std::lock_guard<std::mutex> lockGuard(mutex_);
        if (backend_ == nullptr || config_.windowID == 0) return invalid("Android native window is detached");
        backend = backend_;
        owner = backendOwner_;
        config = config_;
    }

    AndroidGraphicsSurfaceConfig graphics;
    graphics.api = api;
    graphics.windowID = config.windowID;
    graphics.width = config.width;
    graphics.height = config.height;
    graphics.screenWidth = config.screenWidth;
    graphics.screenHeight = config.screenHeight;
    graphics.inputKey = config.inputKey;

    if (owner) {
        return drawableOnly
            ? AndroidGraphicsSurface::createDrawable(std::move(owner), std::move(graphics), out)
            : AndroidGraphicsSurface::create(std::move(owner), std::move(graphics), out);
    }
    return drawableOnly
        ? AndroidGraphicsSurface::createDrawable(*backend, std::move(graphics), out)
        : AndroidGraphicsSurface::create(*backend, std::move(graphics), out);
}

core::Status AndroidNativeWindow::createGraphicsSurface(AndroidGraphicsAPI api,
                                                        AndroidGraphicsSurface& out) const {
    return makeGraphicsTarget(api, false, out);
}

core::Status AndroidNativeWindow::createGraphicsDrawable(AndroidGraphicsAPI api,
                                                         AndroidGraphicsSurface& out) const {
    return makeGraphicsTarget(api, true, out);
}

AndroidNativeWindowSnapshot AndroidNativeWindow::snapshot() const noexcept {
    std::lock_guard<std::mutex> lockGuard(mutex_);
    AndroidNativeWindowSnapshot snapshot;
    snapshot.windowID = config_.windowID;
    snapshot.width = config_.width;
    snapshot.height = config_.height;
    snapshot.format = config_.format;
    return snapshot;
}

AndroidWindowID AndroidNativeWindow::windowID() const noexcept {
    return snapshot().windowID;
}

uint32_t AndroidNativeWindow::width() const noexcept {
    return snapshot().width;
}

uint32_t AndroidNativeWindow::height() const noexcept {
    return snapshot().height;
}

AndroidNativeWindowFormat AndroidNativeWindow::format() const noexcept {
    return snapshot().format;
}

bool AndroidNativeWindow::locked() const noexcept {
    std::lock_guard<std::mutex> lockGuard(mutex_);
    return locked_;
}

bool AndroidNativeWindow::ownsBackendLifetime() const noexcept {
    std::lock_guard<std::mutex> lockGuard(mutex_);
    return backendOwner_ != nullptr;
}

}  // namespace mosaic::android
