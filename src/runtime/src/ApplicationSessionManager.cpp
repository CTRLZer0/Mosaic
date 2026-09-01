/*
 * Mosaic — application lifecycle/session manager.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative lifecycle transitions coordinated with workspaces.
 * Changelog:
 * - 2026-08-28: initial multi-application lifecycle implementation.
 */
#include <mosaic/runtime/ApplicationSessionManager.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace mosaic::runtime {
namespace {

bool containsState(const std::vector<ApplicationSessionState>& states,
                   ApplicationSessionState value) {
    return std::find(states.begin(), states.end(), value) != states.end();
}

}  // namespace

ApplicationSessionManager::ApplicationSessionManager(
    windowserver::WorkspaceManager& workspace,
    std::shared_ptr<ApplicationSessionBackend> backend)
    : workspace_(workspace), backend_(std::move(backend)) {}

bool ApplicationSessionManager::isLive(ApplicationSessionState state) noexcept {
    return state != ApplicationSessionState::Terminated &&
           state != ApplicationSessionState::Failed;
}

core::Status ApplicationSessionManager::missing(ApplicationSessionID id) {
    return core::Status::error(core::StatusCode::NotFound,
                               "application session does not exist: " + std::to_string(id));
}

core::Status ApplicationSessionManager::createSession(std::string appKey,
                                                       std::string containerRoot,
                                                       ApplicationSessionID& outID) {
    if (appKey.empty() || containerRoot.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "application session requires app identity and container root");
    }

    ApplicationSessionID id = 0;
    {
        std::lock_guard lock(mutex_);
        for (const auto& record : sessions_) {
            if (record.snapshot.appKey == appKey && isLive(record.snapshot.state)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "application already has a live session");
            }
        }
        if (nextID_ == 0 || nextID_ == std::numeric_limits<ApplicationSessionID>::max()) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "application session id space exhausted");
        }
        id = nextID_++;
    }

    const auto workspaceStatus = workspace_.registerSession(id, appKey);
    if (!workspaceStatus) return workspaceStatus;

    SessionRecord record;
    record.snapshot.id = id;
    record.snapshot.appKey = std::move(appKey);
    record.snapshot.containerRoot = std::move(containerRoot);
    record.snapshot.state = ApplicationSessionState::Launching;
    record.snapshot.revision = 1;

    {
        std::lock_guard lock(mutex_);
        // A concurrent creator may have raced us after the first duplicate
        // check. Roll back the workspace instead of admitting two live writers.
        for (const auto& existing : sessions_) {
            if (existing.snapshot.appKey == record.snapshot.appKey &&
                isLive(existing.snapshot.state)) {
                (void)workspace_.unregisterSession(id, false);
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "application already has a live session");
            }
        }
        sessions_.push_back(std::move(record));
    }

    outID = id;
    return core::Status::ok();
}

core::Status ApplicationSessionManager::markRunning(ApplicationSessionID id) {
    std::lock_guard lock(mutex_);
    const auto found = std::find_if(sessions_.begin(), sessions_.end(),
                                    [&](const auto& record) { return record.snapshot.id == id; });
    if (found == sessions_.end()) return missing(id);
    if (found->transitionInFlight || found->snapshot.state != ApplicationSessionState::Launching) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "session can only become running after launch");
    }
    found->snapshot.state = ApplicationSessionState::Running;
    found->snapshot.lastError.clear();
    ++found->snapshot.revision;
    return core::Status::ok();
}

core::Status ApplicationSessionManager::performBackendTransition(
    ApplicationSessionID id,
    std::vector<ApplicationSessionState> allowed,
    ApplicationSessionState pending,
    ApplicationSessionState completed,
    BackendAction action,
    bool freezeWindows,
    bool showWindows,
    bool closeWindows) {
    if (!backend_) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "application lifecycle backend is not configured");
    }

    ApplicationSessionSnapshot callSnapshot;
    ApplicationSessionState previousState = ApplicationSessionState::Failed;
    uint64_t pendingRevision = 0;
    {
        std::lock_guard lock(mutex_);
        const auto found = std::find_if(sessions_.begin(), sessions_.end(),
                                        [&](const auto& record) { return record.snapshot.id == id; });
        if (found == sessions_.end()) return missing(id);
        if (found->transitionInFlight || !containsState(allowed, found->snapshot.state)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "application session lifecycle transition is not allowed");
        }
        previousState = found->snapshot.state;
        callSnapshot = found->snapshot;
        found->transitionInFlight = true;
        found->snapshot.state = pending;
        found->snapshot.lastError.clear();
        pendingRevision = ++found->snapshot.revision;
        callSnapshot.revision = pendingRevision;
    }

    core::Status backendStatus;
    switch (action) {
        case BackendAction::Suspend:
            backendStatus = backend_->suspend(callSnapshot);
            break;
        case BackendAction::Resume:
            backendStatus = backend_->resume(callSnapshot);
            break;
        case BackendAction::Hibernate:
            backendStatus = backend_->hibernate(callSnapshot);
            break;
        case BackendAction::TerminateGracefully:
            backendStatus = backend_->terminate(callSnapshot, SessionTerminationMode::Graceful);
            break;
        case BackendAction::TerminateForce:
            backendStatus = backend_->terminate(callSnapshot, SessionTerminationMode::Force);
            break;
    }

    // Change window presentation only after the process operation succeeded;
    // a failed pause/checkpoint must leave the live UI accessible for recovery.
    core::Status workspaceStatus = core::Status::ok();
    if (backendStatus) {
        if (closeWindows) {
            workspaceStatus = workspace_.unregisterSession(id, true);
        } else if (freezeWindows) {
            workspaceStatus = workspace_.freezeSession(id);
        } else if (showWindows) {
            workspaceStatus = workspace_.showSession(id);
        }
    }

    std::lock_guard lock(mutex_);
    const auto found = std::find_if(sessions_.begin(), sessions_.end(),
                                    [&](const auto& record) { return record.snapshot.id == id; });
    if (found == sessions_.end()) return missing(id);
    if (!found->transitionInFlight || found->snapshot.revision != pendingRevision) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "application session changed during lifecycle transition");
    }

    found->transitionInFlight = false;
    if (!backendStatus || !workspaceStatus) {
        const auto failure = !backendStatus ? backendStatus : workspaceStatus;
        // Restore the exact stable state that preceded the backend operation.
        found->snapshot.state = previousState;
        found->snapshot.lastError = failure.message;
        ++found->snapshot.revision;
        return failure;
    }

    found->snapshot.state = completed;
    found->snapshot.lastError.clear();
    ++found->snapshot.revision;
    return core::Status::ok();
}

core::Status ApplicationSessionManager::suspend(ApplicationSessionID id) {
    return performBackendTransition(id,
                                    {ApplicationSessionState::Running},
                                    ApplicationSessionState::Suspending,
                                    ApplicationSessionState::Suspended,
                                    BackendAction::Suspend,
                                    true, false, false);
}

core::Status ApplicationSessionManager::resume(ApplicationSessionID id) {
    // The backend distinguishes a paused process from a cold checkpoint using
    // the state in the snapshot it receives.
    return performBackendTransition(id,
                                    {ApplicationSessionState::Suspended,
                                     ApplicationSessionState::Hibernated},
                                    ApplicationSessionState::Resuming,
                                    ApplicationSessionState::Running,
                                    BackendAction::Resume,
                                    false, true, false);
}

core::Status ApplicationSessionManager::hibernate(ApplicationSessionID id) {
    return performBackendTransition(id,
                                    {ApplicationSessionState::Running,
                                     ApplicationSessionState::Suspended},
                                    ApplicationSessionState::Hibernating,
                                    ApplicationSessionState::Hibernated,
                                    BackendAction::Hibernate,
                                    true, false, false);
}

core::Status ApplicationSessionManager::terminate(ApplicationSessionID id,
                                                   SessionTerminationMode mode) {
    return performBackendTransition(
        id,
        {ApplicationSessionState::Launching,
         ApplicationSessionState::Running,
         ApplicationSessionState::Suspended,
         ApplicationSessionState::Hibernated},
        ApplicationSessionState::Terminating,
        ApplicationSessionState::Terminated,
        mode == SessionTerminationMode::Graceful ? BackendAction::TerminateGracefully
                                                 : BackendAction::TerminateForce,
        false, false, true);
}

core::Status ApplicationSessionManager::markFailed(ApplicationSessionID id,
                                                    std::string reason) {
    {
        std::lock_guard lock(mutex_);
        const auto found = std::find_if(sessions_.begin(), sessions_.end(),
                                        [&](const auto& record) { return record.snapshot.id == id; });
        if (found == sessions_.end()) return missing(id);
        if (!isLive(found->snapshot.state)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "cannot fail a terminated application session");
        }
        if (found->transitionInFlight) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "cannot mark a session failed during a lifecycle transition");
        }
        found->snapshot.state = ApplicationSessionState::Failed;
        found->snapshot.lastError = std::move(reason);
        ++found->snapshot.revision;
    }
    return workspace_.unregisterSession(id, true);
}

std::optional<ApplicationSessionID> ApplicationSessionManager::liveSessionForApp(
    std::string_view appKey) const {
    std::lock_guard lock(mutex_);
    for (const auto& record : sessions_) {
        if (record.snapshot.appKey == appKey && isLive(record.snapshot.state)) {
            return record.snapshot.id;
        }
    }
    return std::nullopt;
}

std::optional<ApplicationSessionSnapshot> ApplicationSessionManager::session(
    ApplicationSessionID id) const {
    std::lock_guard lock(mutex_);
    const auto found = std::find_if(sessions_.begin(), sessions_.end(),
                                    [&](const auto& record) { return record.snapshot.id == id; });
    return found == sessions_.end() ? std::nullopt
                                    : std::optional<ApplicationSessionSnapshot>(found->snapshot);
}

std::vector<ApplicationSessionSnapshot> ApplicationSessionManager::snapshot() const {
    std::lock_guard lock(mutex_);
    std::vector<ApplicationSessionSnapshot> result;
    result.reserve(sessions_.size());
    for (const auto& record : sessions_) result.push_back(record.snapshot);
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.id < right.id;
    });
    return result;
}

}  // namespace mosaic::runtime
