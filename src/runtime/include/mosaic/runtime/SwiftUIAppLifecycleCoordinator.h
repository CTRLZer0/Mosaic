/*
 * Mosaic — SwiftUI application lifecycle coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds SwiftUI App.main ownership to Mosaic's existing application
 * session and scene backends without introducing a parallel lifecycle model.
 * Changelog:
 * - 2026-08-30: map guest scene instance ids to authoritative SwiftUISceneIDs.
 * - 2026-08-30: initial App.main ownership and scene lifecycle coordination.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/runtime/ApplicationSessionManager.h>
#include <mosaic/runtime/SwiftUISceneCoordinator.h>

namespace mosaic::runtime {

enum class SwiftUIAppMainOwnership : uint8_t {
    Undecided,
    HostSwiftUIFallback,
    MosaicManaged,
};

struct SwiftUIAppLifecycleSnapshot {
    ApplicationSessionID sessionID = 0;
    bool appMainIntercepted = false;
    bool lifecycleBridgeAvailable = false;
    SwiftUIAppMainOwnership ownership = SwiftUIAppMainOwnership::Undecided;
    uint64_t revision = 0;
};

struct SwiftUISceneInstanceBinding {
    ApplicationSessionID sessionID = 0;
    uint64_t guestInstanceID = 0;
    SwiftUISceneID sceneID = 0;
};

/// Stores only SwiftUI-specific bootstrap ownership and guest-to-core identity
/// bindings. Application lifecycle, window state and scene geometry remain
/// authoritative in ApplicationSessionManager, WorkspaceManager and WindowServer.
class SwiftUIAppLifecycleCoordinator {
public:
    SwiftUIAppLifecycleCoordinator(ApplicationSessionManager& sessions,
                                   SwiftUISceneCoordinator& scenes)
        : sessions_(sessions), scenes_(scenes) {}

    /// Attach SwiftUI semantics to an already-created Mosaic application
    /// session. This intentionally does not create another session namespace.
    core::Status attach(ApplicationSessionID sessionID);

    /// Record the intercepted App.main call and decide whether Mosaic may own
    /// the lifecycle. A missing bridge always falls back to host SwiftUI.
    core::Status interceptAppMain(ApplicationSessionID sessionID,
                                  bool lifecycleBridgeAvailable,
                                  bool allowMosaicOwnership,
                                  SwiftUIAppMainOwnership& outOwnership);

    /// Create a guest scene through the existing SwiftUISceneCoordinator. The
    /// first managed scene transitions the existing application session from
    /// Launching to Running.
    core::Status createScene(ApplicationSessionID sessionID,
                             SwiftUISceneDescriptor descriptor,
                             SwiftUISceneID& outSceneID);

    /// Bind the facade/runner's 64-bit scene instance identity to the scene id
    /// produced by SwiftUISceneCoordinator. Only this identity mapping is kept;
    /// frame/focus/visibility remain in WindowServer.
    core::Status createSceneInstance(ApplicationSessionID sessionID,
                                     uint64_t guestInstanceID,
                                     SwiftUISceneDescriptor descriptor,
                                     SwiftUISceneID& outSceneID);
    core::Status mutateSceneInstance(ApplicationSessionID sessionID,
                                     uint64_t guestInstanceID,
                                     windowserver::WindowMutation mutation);
    core::Status closeSceneInstance(ApplicationSessionID sessionID,
                                    uint64_t guestInstanceID);

    std::optional<SwiftUISceneInstanceBinding> sceneInstance(
        ApplicationSessionID sessionID,
        uint64_t guestInstanceID) const;

    core::Status suspend(ApplicationSessionID sessionID);
    core::Status resume(ApplicationSessionID sessionID);
    core::Status terminate(
        ApplicationSessionID sessionID,
        SessionTerminationMode mode = SessionTerminationMode::Graceful);

    std::optional<SwiftUIAppLifecycleSnapshot> snapshot(
        ApplicationSessionID sessionID) const;

private:
    static core::Status missing(ApplicationSessionID id);
    SwiftUIAppLifecycleSnapshot* findLocked(ApplicationSessionID id);
    const SwiftUIAppLifecycleSnapshot* findLocked(ApplicationSessionID id) const;
    SwiftUISceneInstanceBinding* findSceneBindingLocked(
        ApplicationSessionID sessionID, uint64_t guestInstanceID);
    const SwiftUISceneInstanceBinding* findSceneBindingLocked(
        ApplicationSessionID sessionID, uint64_t guestInstanceID) const;

    ApplicationSessionManager& sessions_;
    SwiftUISceneCoordinator& scenes_;
    mutable std::mutex mutex_;
    std::vector<SwiftUIAppLifecycleSnapshot> applications_;
    std::vector<SwiftUISceneInstanceBinding> sceneBindings_;
};

const char* swiftUIAppMainOwnershipName(SwiftUIAppMainOwnership ownership) noexcept;

}  // namespace mosaic::runtime
