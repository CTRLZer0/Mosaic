/*
 * Mosaic — Android Activity window lifecycle bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps Activity visibility/focus/resize/surface lifecycle onto Mosaic's
 *         existing WindowServer and generic guest-window/SurfaceSlot path.
 *         It owns no parallel Android window model.
 * Changelog:
 * - 2026-08-31: expose SurfaceSlot-first BGRA presentation for Activity content.
 * - 2026-08-31: remember delivered tombstones across retirement retries.
 * - 2026-08-31: make tombstone/retirement one-way across transport backpressure.
 * - 2026-08-31: track host-presentation backpressure without reverting WindowServer state.
 * - 2026-08-31: initial Activity-to-WindowServer lifecycle bridge.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidActivityWindowState : uint8_t {
    Created,
    Started,
    Resumed,
    Paused,
    Stopped,
    Destroyed,
};

struct AndroidActivityWindowConfig {
    std::string title;
    std::string inputKey;
    windowserver::WindowFrame initialFrame;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
};

/// Lightweight semantic owner for one Android Activity top-level window.
///
/// The session deliberately stores only lifecycle state and the WindowServer
/// identity returned by AndroidPlatformBackend. Logical geometry, z-order,
/// visibility, focus and hit testing remain authoritative in WindowServer.
class AndroidActivityWindowSession {
public:
    AndroidActivityWindowSession() = default;

    static core::Status create(AndroidPlatformBackend& backend,
                               AndroidActivityWindowConfig config,
                               AndroidActivityWindowSession& out);

    core::Status start();
    core::Status resume();
    core::Status pause();
    core::Status stop();
    core::Status resize(windowserver::WindowFrame frame);

    /// Direct IOSurface compatibility path, retained for diagnostics and
    /// in-process providers. Cross-runner Android rendering should prefer
    /// presentBGRA(), which uses Mosaic SurfaceSlot.
    core::Status presentSurface(uint32_t surfaceID,
                                uint32_t surfaceWidth,
                                uint32_t surfaceHeight);

    /// Primary Android frame path: publishes a BGRA frame through the existing
    /// toolkit-neutral Mosaic SurfaceSlot double buffer. The host consumes it
    /// through the same WindowServer-backed Metal compositor used by Qt.
    core::Status presentBGRA(std::span<const uint8_t> pixels,
                             uint32_t width,
                             uint32_t height,
                             uint32_t sourceStride);

    /// Retries the pending metadata/tombstone after ProcessTransport
    /// backpressure. Lifecycle state remains authoritative in WindowServer.
    core::Status flushPresentation();

    /// Publishes a dead-window tombstone before deleting WindowServer state so
    /// the shared host compositor cannot retain a stale backing view.
    core::Status destroy();

    AndroidWindowID windowID() const noexcept { return windowID_; }
    AndroidActivityWindowState state() const noexcept { return state_; }
    bool presentationDirty() const noexcept { return presentationDirty_; }
    bool retirementPending() const noexcept { return retirementPending_; }
    bool valid() const noexcept {
        return backend_ != nullptr && windowID_ != 0 &&
               state_ != AndroidActivityWindowState::Destroyed && !retirementPending_;
    }

private:
    core::Status publishMetadata(bool alive);
    core::Status mutateAndPublish(windowserver::WindowMutation mutation,
                                  AndroidActivityWindowState nextState);

    AndroidPlatformBackend* backend_ = nullptr;
    AndroidActivityWindowConfig config_;
    AndroidWindowID windowID_ = 0;
    AndroidActivityWindowState state_ = AndroidActivityWindowState::Destroyed;
    bool presentationDirty_ = false;
    bool retirementPending_ = false;
    bool tombstoneDelivered_ = false;
};

}  // namespace mosaic::android
