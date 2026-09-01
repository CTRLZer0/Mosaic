/*
 * Mosaic — application lifecycle/session manager.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative multi-application lifecycle state and safe transitions.
 * Changelog:
 * - 2026-08-28: keep lifecycle backend aligned with the AOT-only execution policy.
 * - 2026-08-28: initial launch/suspend/hibernate/resume/termination state machine.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/windowserver/WorkspaceManager.h>

namespace mosaic::runtime {

using ApplicationSessionID = uint64_t;

enum class ApplicationSessionState {
    Launching,
    Running,
    Suspending,
    Suspended,
    Resuming,
    Hibernating,
    Hibernated,
    Terminating,
    Terminated,
    Failed,
};

enum class SessionTerminationMode {
    Graceful,
    Force,
};

struct ApplicationSessionSnapshot {
    ApplicationSessionID id = 0;
    std::string appKey;
    std::string containerRoot;
    ApplicationSessionState state = ApplicationSessionState::Launching;
    uint64_t revision = 0;
    std::string lastError;
};

/// Process-specific actions live behind this interface so the lifecycle model
/// does not depend on one AOT runner transport (in-process host validation,
/// isolated extension slots, or a future AOT runner implementation). It does
/// not introduce a JIT fallback or alter Mosaic's AOT-only device policy.
/// Implementations must not call back into ApplicationSessionManager while a
/// method is executing.
class ApplicationSessionBackend {
public:
    virtual ~ApplicationSessionBackend() = default;

    virtual core::Status suspend(const ApplicationSessionSnapshot& session) = 0;
    virtual core::Status resume(const ApplicationSessionSnapshot& session) = 0;

    /// Hibernation is deliberately defined as a safe cold checkpoint: persist
    /// application/restoration state and release live execution resources.
    /// Serializing arbitrary native process memory is not part of this contract.
    virtual core::Status hibernate(const ApplicationSessionSnapshot& session) = 0;

    /// Graceful termination should first request the guest's normal application
    /// termination path (document saves, delegates, terminators), falling back
    /// to Force only when the caller explicitly requests it.
    virtual core::Status terminate(const ApplicationSessionSnapshot& session,
                                   SessionTerminationMode mode) = 0;
};

/// Central lifecycle authority for simultaneously installed/running apps.
/// There is at most one live session for a given app key; relaunching that app
/// should activate/focus the existing session instead of creating competing
/// writers for the same persistent container.
class ApplicationSessionManager {
public:
    ApplicationSessionManager(windowserver::WorkspaceManager& workspace,
                              std::shared_ptr<ApplicationSessionBackend> backend);

    core::Status createSession(std::string appKey,
                               std::string containerRoot,
                               ApplicationSessionID& outID);
    core::Status markRunning(ApplicationSessionID id);

    core::Status suspend(ApplicationSessionID id);
    core::Status resume(ApplicationSessionID id);
    core::Status hibernate(ApplicationSessionID id);
    core::Status terminate(ApplicationSessionID id,
                           SessionTerminationMode mode = SessionTerminationMode::Graceful);
    core::Status markFailed(ApplicationSessionID id, std::string reason);

    std::optional<ApplicationSessionID> liveSessionForApp(std::string_view appKey) const;
    std::optional<ApplicationSessionSnapshot> session(ApplicationSessionID id) const;
    std::vector<ApplicationSessionSnapshot> snapshot() const;

private:
    struct SessionRecord {
        ApplicationSessionSnapshot snapshot;
        bool transitionInFlight = false;
    };

    enum class BackendAction {
        Suspend,
        Resume,
        Hibernate,
        TerminateGracefully,
        TerminateForce,
    };

    core::Status performBackendTransition(ApplicationSessionID id,
                                          std::vector<ApplicationSessionState> allowed,
                                          ApplicationSessionState pending,
                                          ApplicationSessionState completed,
                                          BackendAction action,
                                          bool freezeWindows,
                                          bool showWindows,
                                          bool closeWindows);
    static bool isLive(ApplicationSessionState state) noexcept;
    static core::Status missing(ApplicationSessionID id);

    windowserver::WorkspaceManager& workspace_;
    std::shared_ptr<ApplicationSessionBackend> backend_;
    mutable std::mutex mutex_;
    std::vector<SessionRecord> sessions_;
    ApplicationSessionID nextID_ = 1;
};

}  // namespace mosaic::runtime
