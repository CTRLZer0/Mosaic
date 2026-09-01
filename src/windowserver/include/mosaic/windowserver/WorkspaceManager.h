/*
 * Mosaic — multi-application workspace coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: groups guest windows by application session without owning rendering.
 * Changelog:
 * - 2026-08-28: distinguish user minimization from hidden/frozen presentation.
 * - 2026-08-28: initial multi-session visibility, freeze and focus coordination.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/windowserver/WindowServer.h>

namespace mosaic::windowserver {

using WorkspaceSessionID = uint64_t;

enum class SessionPresentationState {
    Active,
    Minimized,
    Hidden,
    Frozen,
};

struct WorkspaceSessionSnapshot {
    WorkspaceSessionID sessionID = 0;
    std::string appKey;
    SessionPresentationState presentation = SessionPresentationState::Active;
    std::vector<WindowID> windows;
    std::vector<WindowID> restoreVisibleWindows;
};

/// Coordinates multiple application sessions on top of the authoritative
/// WindowServer. It owns only session-to-window membership and presentation
/// policy; WindowServer remains the single owner of geometry, z-order, focus
/// and input state.
class WorkspaceManager {
public:
    explicit WorkspaceManager(WindowServer& windowServer) : windowServer_(windowServer) {}

    core::Status registerSession(WorkspaceSessionID sessionID, std::string appKey);
    core::Status unregisterSession(WorkspaceSessionID sessionID, bool destroyWindows = false);

    core::Status attachWindow(WorkspaceSessionID sessionID, WindowID windowID);
    core::Status detachWindow(WorkspaceSessionID sessionID, WindowID windowID);

    /// User-visible minimization. The application keeps running; only its
    /// presentation is hidden until showSession() restores the previous set of
    /// visible windows. This state is intentionally separate from suspension.
    core::Status minimizeSession(WorkspaceSessionID sessionID);

    /// Hide a session for host/presenter policy while remembering which of its
    /// windows were visible. Unlike Minimized, this is not a user-facing state.
    core::Status hideSession(WorkspaceSessionID sessionID);

    /// Freeze presentation for a suspended/hibernated session. Rendering may
    /// keep a cached snapshot, but live guest windows are removed from hit
    /// testing and focus until thawed.
    core::Status freezeSession(WorkspaceSessionID sessionID);

    /// Restore the windows that were visible before minimize/hide/freeze.
    /// Other apps remain visible, enabling real multi-application workspaces.
    core::Status showSession(WorkspaceSessionID sessionID);

    /// Raise the top-most visible window owned by the requested session.
    core::Status focusSession(WorkspaceSessionID sessionID);

    std::optional<WorkspaceSessionID> sessionForWindow(WindowID windowID) const;
    std::optional<WorkspaceSessionSnapshot> session(WorkspaceSessionID sessionID) const;
    std::vector<WorkspaceSessionSnapshot> snapshot() const;

private:
    struct SessionState {
        std::string appKey;
        SessionPresentationState presentation = SessionPresentationState::Active;
        std::unordered_set<WindowID> windows;
        std::unordered_set<WindowID> restoreVisibleWindows;
    };

    core::Status setPresentation(WorkspaceSessionID sessionID,
                                 SessionPresentationState presentation);
    static core::Status missingSession(WorkspaceSessionID sessionID);
    static WorkspaceSessionSnapshot makeSnapshot(WorkspaceSessionID sessionID,
                                                 const SessionState& state);

    WindowServer& windowServer_;
    mutable std::mutex mutex_;
    std::unordered_map<WorkspaceSessionID, SessionState> sessions_;
    std::unordered_map<WindowID, WorkspaceSessionID> windowOwners_;
};

}  // namespace mosaic::windowserver
