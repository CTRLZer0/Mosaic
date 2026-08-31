/*
 * Mosaic — Android Activity window lifecycle bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Activity lifecycle adaptation over Mosaic WindowServer and the shared
 *         guest-window surface transport.
 * Changelog:
 * - 2026-08-31: remember tombstone delivery across retirement retries.
 * - 2026-08-31: make Activity retirement one-way until tombstone delivery completes.
 * - 2026-08-31: preserve WindowServer lifecycle state under presentation backpressure.
 * - 2026-08-31: initial Activity visibility/focus/resize/surface lifecycle.
 */
#include <mosaic/android/AndroidActivityWindow.h>

#include <mosaic/core/GuestWindowProtocol.h>

#include <utility>

namespace mosaic::android {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status publicationStatus(process::ProcessIOStatus status,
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
            return invalid(std::string(operation) + " contains invalid window surface metadata");
    }
    return core::Status::error(core::StatusCode::InternalError,
                               "unknown Android window publication status");
}

bool canStart(AndroidActivityWindowState state) noexcept {
    return state == AndroidActivityWindowState::Created ||
           state == AndroidActivityWindowState::Stopped;
}

bool canResume(AndroidActivityWindowState state) noexcept {
    return state == AndroidActivityWindowState::Started ||
           state == AndroidActivityWindowState::Paused;
}

}  // namespace

core::Status AndroidActivityWindowSession::create(AndroidPlatformBackend& backend,
                                                  AndroidActivityWindowConfig config,
                                                  AndroidActivityWindowSession& out) {
    if (config.title.empty()) config.title = "Activity";
    if (!core::isGuestWindowProtocolToken(config.inputKey)) {
        return invalid("Android Activity window input key is not transport-safe");
    }
    if (config.screenWidth == 0 || config.screenHeight == 0 ||
        config.screenWidth > core::kGuestWindowMaximumExtent ||
        config.screenHeight > core::kGuestWindowMaximumExtent) {
        return invalid("Android Activity logical screen size is invalid");
    }

    const AndroidWindowID id = backend.createWindow(config.title, config.initialFrame);
    if (id == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Mosaic WindowServer rejected Android Activity window");
    }

    AndroidActivityWindowSession candidate;
    candidate.backend_ = &backend;
    candidate.config_ = std::move(config);
    candidate.windowID_ = id;
    candidate.state_ = AndroidActivityWindowState::Created;
    out = std::move(candidate);
    return core::Status::ok();
}

core::Status AndroidActivityWindowSession::publishMetadata(bool alive) {
    if (backend_ == nullptr || windowID_ == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android Activity window session is detached");
    }

    AndroidWindowSurface metadata;
    metadata.inputKey = config_.inputKey;
    metadata.windowID = windowID_;
    metadata.screenWidth = config_.screenWidth;
    metadata.screenHeight = config_.screenHeight;
    metadata.alive = alive;
    const auto status = publicationStatus(backend_->publishWindowSurface(metadata),
                                          alive ? "Android Activity metadata publication"
                                                : "Android Activity tombstone publication");
    presentationDirty_ = !status;
    if (!alive && status) tombstoneDelivered_ = true;
    return status;
}

core::Status AndroidActivityWindowSession::mutateAndPublish(
    windowserver::WindowMutation mutation,
    AndroidActivityWindowState nextState) {
    if (!valid()) return invalid("Android Activity window session is not active");

    auto status = backend_->mutateWindow(windowID_, std::move(mutation));
    if (!status) return status;

    // WindowServer is the authoritative state owner. Advance lifecycle state as
    // soon as its atomic mutation succeeds; host transport backpressure only
    // marks presentation dirty and must never create a second logical truth.
    state_ = nextState;
    return publishMetadata(true);
}

core::Status AndroidActivityWindowSession::start() {
    if (!valid() || !canStart(state_)) {
        return invalid("Android Activity start is invalid for current window state");
    }
    windowserver::WindowMutation mutation;
    mutation.visible = true;
    mutation.focused = false;
    return mutateAndPublish(std::move(mutation), AndroidActivityWindowState::Started);
}

core::Status AndroidActivityWindowSession::resume() {
    if (!valid() || !canResume(state_)) {
        return invalid("Android Activity resume is invalid for current window state");
    }
    windowserver::WindowMutation mutation;
    mutation.visible = true;
    mutation.focused = true;
    return mutateAndPublish(std::move(mutation), AndroidActivityWindowState::Resumed);
}

core::Status AndroidActivityWindowSession::pause() {
    if (!valid() || state_ != AndroidActivityWindowState::Resumed) {
        return invalid("Android Activity pause is invalid for current window state");
    }
    windowserver::WindowMutation mutation;
    mutation.focused = false;
    return mutateAndPublish(std::move(mutation), AndroidActivityWindowState::Paused);
}

core::Status AndroidActivityWindowSession::stop() {
    if (!valid() ||
        (state_ != AndroidActivityWindowState::Started &&
         state_ != AndroidActivityWindowState::Resumed &&
         state_ != AndroidActivityWindowState::Paused)) {
        return invalid("Android Activity stop is invalid for current window state");
    }
    windowserver::WindowMutation mutation;
    mutation.visible = false;
    mutation.focused = false;
    return mutateAndPublish(std::move(mutation), AndroidActivityWindowState::Stopped);
}

core::Status AndroidActivityWindowSession::resize(windowserver::WindowFrame frame) {
    if (!valid()) return invalid("Android Activity resize requires an active window");
    windowserver::WindowMutation mutation;
    mutation.frame = frame;
    return mutateAndPublish(std::move(mutation), state_);
}

core::Status AndroidActivityWindowSession::presentSurface(uint32_t surfaceID,
                                                          uint32_t surfaceWidth,
                                                          uint32_t surfaceHeight) {
    if (!valid()) return invalid("Android Activity surface requires an active window");
    if (surfaceID == 0 || surfaceWidth == 0 || surfaceHeight == 0) {
        return invalid("Android Activity backing surface is incomplete");
    }

    AndroidWindowSurface surface;
    surface.surfaceID = surfaceID;
    surface.surfaceWidth = surfaceWidth;
    surface.surfaceHeight = surfaceHeight;
    surface.inputKey = config_.inputKey;
    surface.windowID = windowID_;
    surface.screenWidth = config_.screenWidth;
    surface.screenHeight = config_.screenHeight;
    surface.alive = true;
    const auto status = publicationStatus(backend_->publishWindowSurface(surface),
                                          "Android Activity surface publication");
    presentationDirty_ = !status;
    return status;
}

core::Status AndroidActivityWindowSession::flushPresentation() {
    if (backend_ == nullptr || windowID_ == 0 ||
        state_ == AndroidActivityWindowState::Destroyed) {
        return invalid("Android Activity presentation retry requires an allocated window");
    }
    if (!presentationDirty_) return core::Status::ok();
    return publishMetadata(!retirementPending_);
}

core::Status AndroidActivityWindowSession::destroy() {
    if (state_ == AndroidActivityWindowState::Destroyed) return core::Status::ok();
    if (backend_ == nullptr || windowID_ == 0) {
        presentationDirty_ = false;
        retirementPending_ = false;
        tombstoneDelivered_ = false;
        state_ = AndroidActivityWindowState::Destroyed;
        return core::Status::ok();
    }

    // Retirement is one-way. Once requested, normal lifecycle/surface methods
    // stop accepting work even if the tombstone is temporarily backpressured.
    retirementPending_ = true;

    // Keep WindowServer state alive while the tombstone is encoded so the
    // publication derives its final geometry/z-order from the authoritative
    // descriptor. A successful flushPresentation() may have delivered it.
    if (!tombstoneDelivered_) {
        auto status = publishMetadata(false);
        if (!status) return status;
    }

    auto status = backend_->destroyWindow(windowID_);
    if (!status) return status;

    windowID_ = 0;
    backend_ = nullptr;
    presentationDirty_ = false;
    retirementPending_ = false;
    tombstoneDelivered_ = false;
    state_ = AndroidActivityWindowState::Destroyed;
    return core::Status::ok();
}

}  // namespace mosaic::android
