/*
 * Mosaic — SwiftUI guest scene coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: translates SwiftUI Scene identity/lifecycle onto the existing
 * WorkspaceManager and authoritative WindowServer backends.
 * Changelog:
 * - 2026-08-30: model WindowGroup/Document as multi-instance scene definitions.
 * - 2026-08-30: initial scene-to-workspace/window translation layer.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/windowserver/WindowServer.h>
#include <mosaic/windowserver/WorkspaceManager.h>

namespace mosaic::runtime {

using SwiftUISceneID = uint64_t;

enum class SwiftUISceneKind : uint8_t {
    WindowGroup,
    Window,
    Settings,
    Document,
};

struct SwiftUISceneDescriptor {
    /// Identity of the SwiftUI scene definition. WindowGroup and Document may
    /// have multiple active instances with the same semantic id; Window and
    /// Settings are singleton definitions within one application session.
    std::string semanticID;
    SwiftUISceneKind kind = SwiftUISceneKind::WindowGroup;
    std::string title;
    windowserver::WindowFrame initialFrame;
    bool visible = true;
    bool focused = false;
};

/// Scene state intentionally contains identities only. Geometry, visibility,
/// focus and z-order remain authoritative in WindowServer and are queried from
/// that backend rather than shadowed in a SwiftUI-specific model.
struct SwiftUISceneSnapshot {
    SwiftUISceneID id = 0;
    std::string semanticID;
    SwiftUISceneKind kind = SwiftUISceneKind::WindowGroup;
    windowserver::WorkspaceSessionID sessionID = 0;
    windowserver::WindowID windowID = 0;
};

class SwiftUISceneCoordinator {
public:
    SwiftUISceneCoordinator(windowserver::WindowServer& windowServer,
                            windowserver::WorkspaceManager& workspace)
        : windowServer_(windowServer), workspace_(workspace) {}

    core::Status createScene(windowserver::WorkspaceSessionID sessionID,
                             SwiftUISceneDescriptor descriptor,
                             SwiftUISceneID& outID);
    core::Status mutateScene(SwiftUISceneID id,
                             windowserver::WindowMutation mutation);
    core::Status activateScene(SwiftUISceneID id);
    core::Status closeScene(SwiftUISceneID id);
    core::Status closeScenesForSession(windowserver::WorkspaceSessionID sessionID);

    std::optional<SwiftUISceneSnapshot> scene(SwiftUISceneID id) const;

    /// Returns the oldest active instance for compatibility with singleton
    /// callers. Multi-instance consumers should use scenesForSemanticID().
    std::optional<SwiftUISceneID> sceneForSemanticID(
        windowserver::WorkspaceSessionID sessionID,
        std::string_view semanticID) const;
    std::vector<SwiftUISceneSnapshot> scenesForSemanticID(
        windowserver::WorkspaceSessionID sessionID,
        std::string_view semanticID) const;
    std::vector<SwiftUISceneSnapshot> scenesForSession(
        windowserver::WorkspaceSessionID sessionID) const;

private:
    static core::Status missing(SwiftUISceneID id);

    windowserver::WindowServer& windowServer_;
    windowserver::WorkspaceManager& workspace_;
    mutable std::mutex mutex_;
    std::vector<SwiftUISceneSnapshot> scenes_;
    SwiftUISceneID nextID_ = 1;
};

}  // namespace mosaic::runtime
