/*
 * Mosaic — multi-application workspace coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: session visibility, minimization, freeze/thaw and focus coordination.
 * Changelog:
 * - 2026-08-28: add explicit minimized presentation state.
 * - 2026-08-28: initial multi-session workspace implementation.
 */
#include <mosaic/windowserver/WorkspaceManager.h>

#include <algorithm>
#include <utility>

namespace mosaic::windowserver {

WorkspaceSessionSnapshot WorkspaceManager::makeSnapshot(WorkspaceSessionID sessionID,
                                                        const SessionState& state) {
    WorkspaceSessionSnapshot result;
    result.sessionID = sessionID;
    result.appKey = state.appKey;
    result.presentation = state.presentation;
    result.windows.assign(state.windows.begin(), state.windows.end());
    result.restoreVisibleWindows.assign(state.restoreVisibleWindows.begin(),
                                        state.restoreVisibleWindows.end());
    std::sort(result.windows.begin(), result.windows.end());
    std::sort(result.restoreVisibleWindows.begin(), result.restoreVisibleWindows.end());
    return result;
}

core::Status WorkspaceManager::missingSession(WorkspaceSessionID sessionID) {
    return core::Status::error(core::StatusCode::NotFound,
                               "workspace session does not exist: " +
                                   std::to_string(sessionID));
}

core::Status WorkspaceManager::registerSession(WorkspaceSessionID sessionID,
                                               std::string appKey) {
    if (sessionID == 0 || appKey.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "workspace session requires a non-zero id and app key");
    }
    std::lock_guard lock(mutex_);
    if (sessions_.contains(sessionID)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "workspace session is already registered");
    }
    SessionState state;
    state.appKey = std::move(appKey);
    sessions_.emplace(sessionID, std::move(state));
    return core::Status::ok();
}

core::Status WorkspaceManager::unregisterSession(WorkspaceSessionID sessionID,
                                                 bool destroyWindows) {
    std::vector<WindowID> windows;
    {
        std::lock_guard lock(mutex_);
        const auto found = sessions_.find(sessionID);
        if (found == sessions_.end()) return missingSession(sessionID);
        windows.assign(found->second.windows.begin(), found->second.windows.end());
        for (const auto windowID : windows) windowOwners_.erase(windowID);
        sessions_.erase(found);
    }

    if (!destroyWindows) return core::Status::ok();
    for (const auto windowID : windows) {
        // A guest may have destroyed a window before its session teardown.
        // Treat that as already closed rather than making cleanup brittle.
        const auto status = windowServer_.destroyWindow(windowID);
        if (!status && status.code != core::StatusCode::NotFound) return status;
    }
    return core::Status::ok();
}

core::Status WorkspaceManager::attachWindow(WorkspaceSessionID sessionID,
                                             WindowID windowID) {
    const auto descriptor = windowServer_.window(windowID);
    if (windowID == 0 || !descriptor.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "cannot attach a missing window to a workspace session");
    }

    bool hideAfterAttach = false;
    {
        std::lock_guard lock(mutex_);
        const auto sessionFound = sessions_.find(sessionID);
        if (sessionFound == sessions_.end()) return missingSession(sessionID);
        const auto owner = windowOwners_.find(windowID);
        if (owner != windowOwners_.end() && owner->second != sessionID) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "window already belongs to another workspace session");
        }
        sessionFound->second.windows.insert(windowID);
        windowOwners_[windowID] = sessionID;
        hideAfterAttach = sessionFound->second.presentation != SessionPresentationState::Active &&
                          descriptor->visible;
        if (hideAfterAttach) sessionFound->second.restoreVisibleWindows.insert(windowID);
    }

    if (hideAfterAttach) {
        const auto status = windowServer_.setVisible(windowID, false);
        if (!status && status.code != core::StatusCode::NotFound) return status;
    }
    return core::Status::ok();
}

core::Status WorkspaceManager::detachWindow(WorkspaceSessionID sessionID,
                                             WindowID windowID) {
    std::lock_guard lock(mutex_);
    const auto found = sessions_.find(sessionID);
    if (found == sessions_.end()) return missingSession(sessionID);
    if (!found->second.windows.erase(windowID)) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "window is not attached to the workspace session");
    }
    found->second.restoreVisibleWindows.erase(windowID);
    const auto owner = windowOwners_.find(windowID);
    if (owner != windowOwners_.end() && owner->second == sessionID) windowOwners_.erase(owner);
    return core::Status::ok();
}

core::Status WorkspaceManager::setPresentation(WorkspaceSessionID sessionID,
                                                SessionPresentationState presentation) {
    std::vector<WindowID> windows;
    std::unordered_set<WindowID> restore;
    SessionPresentationState previous = SessionPresentationState::Active;
    {
        std::lock_guard lock(mutex_);
        const auto found = sessions_.find(sessionID);
        if (found == sessions_.end()) return missingSession(sessionID);
        previous = found->second.presentation;
        if (previous == presentation) return core::Status::ok();
        windows.assign(found->second.windows.begin(), found->second.windows.end());
        restore = found->second.restoreVisibleWindows;
    }

    if (presentation == SessionPresentationState::Active) {
        // Restore only windows that were live before the session disappeared.
        for (const auto windowID : restore) {
            if (!windowServer_.window(windowID).has_value()) continue;
            const auto status = windowServer_.setVisible(windowID, true);
            if (!status && status.code != core::StatusCode::NotFound) return status;
        }
    } else {
        std::unordered_set<WindowID> visibleBeforeHide;
        for (const auto windowID : windows) {
            const auto descriptor = windowServer_.window(windowID);
            if (!descriptor.has_value()) continue;
            if (descriptor->visible) visibleBeforeHide.insert(windowID);
            if (descriptor->visible) {
                const auto status = windowServer_.setVisible(windowID, false);
                if (!status && status.code != core::StatusCode::NotFound) return status;
            }
        }
        // Preserve the original restoration set when moving between inactive
        // states (for example Minimized -> Frozen due to memory pressure).
        if (previous == SessionPresentationState::Active) restore = std::move(visibleBeforeHide);
    }

    {
        std::lock_guard lock(mutex_);
        const auto found = sessions_.find(sessionID);
        if (found == sessions_.end()) return missingSession(sessionID);
        found->second.presentation = presentation;
        found->second.restoreVisibleWindows = std::move(restore);
    }
    return core::Status::ok();
}

core::Status WorkspaceManager::minimizeSession(WorkspaceSessionID sessionID) {
    return setPresentation(sessionID, SessionPresentationState::Minimized);
}

core::Status WorkspaceManager::hideSession(WorkspaceSessionID sessionID) {
    return setPresentation(sessionID, SessionPresentationState::Hidden);
}

core::Status WorkspaceManager::freezeSession(WorkspaceSessionID sessionID) {
    return setPresentation(sessionID, SessionPresentationState::Frozen);
}

core::Status WorkspaceManager::showSession(WorkspaceSessionID sessionID) {
    return setPresentation(sessionID, SessionPresentationState::Active);
}

core::Status WorkspaceManager::focusSession(WorkspaceSessionID sessionID) {
    std::unordered_set<WindowID> owned;
    SessionPresentationState presentation;
    {
        std::lock_guard lock(mutex_);
        const auto found = sessions_.find(sessionID);
        if (found == sessions_.end()) return missingSession(sessionID);
        owned = found->second.windows;
        presentation = found->second.presentation;
    }
    if (presentation != SessionPresentationState::Active) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot focus an inactive workspace session");
    }

    const auto desktop = windowServer_.snapshot();
    const WindowDescriptor* candidate = nullptr;
    for (const auto& window : desktop.windows) {
        if (!window.visible || !owned.contains(window.id)) continue;
        if (candidate == nullptr || window.zOrder > candidate->zOrder) candidate = &window;
    }
    if (candidate == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "workspace session has no visible window to focus");
    }
    return windowServer_.focusWindow(candidate->id);
}

std::optional<WorkspaceSessionID> WorkspaceManager::sessionForWindow(WindowID windowID) const {
    std::lock_guard lock(mutex_);
    const auto found = windowOwners_.find(windowID);
    return found == windowOwners_.end() ? std::nullopt
                                        : std::optional<WorkspaceSessionID>(found->second);
}

std::optional<WorkspaceSessionSnapshot> WorkspaceManager::session(
    WorkspaceSessionID sessionID) const {
    std::lock_guard lock(mutex_);
    const auto found = sessions_.find(sessionID);
    if (found == sessions_.end()) return std::nullopt;
    return makeSnapshot(sessionID, found->second);
}

std::vector<WorkspaceSessionSnapshot> WorkspaceManager::snapshot() const {
    std::lock_guard lock(mutex_);
    std::vector<WorkspaceSessionSnapshot> result;
    result.reserve(sessions_.size());
    for (const auto& [sessionID, state] : sessions_) result.push_back(makeSnapshot(sessionID, state));
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.sessionID < right.sessionID;
    });
    return result;
}

}  // namespace mosaic::windowserver
