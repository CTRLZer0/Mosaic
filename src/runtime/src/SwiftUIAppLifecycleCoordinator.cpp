/*
 * Mosaic — SwiftUI application lifecycle coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: App.main ownership layered over ApplicationSessionManager and the
 * existing SwiftUI scene/WindowServer bridge.
 * Changelog:
 * - 2026-08-30: bind guest scene instance ids without shadowing WindowServer state.
 * - 2026-08-30: initial lifecycle ownership implementation.
 */
#include <mosaic/runtime/SwiftUIAppLifecycleCoordinator.h>

#include <algorithm>
#include <string>
#include <utility>

namespace mosaic::runtime {

core::Status SwiftUIAppLifecycleCoordinator::missing(ApplicationSessionID id) {
    return core::Status::error(
        core::StatusCode::NotFound,
        "SwiftUI lifecycle is not attached to application session: " +
            std::to_string(id));
}

SwiftUIAppLifecycleSnapshot* SwiftUIAppLifecycleCoordinator::findLocked(
    ApplicationSessionID id) {
    const auto found = std::find_if(
        applications_.begin(), applications_.end(),
        [&](const auto& application) { return application.sessionID == id; });
    return found == applications_.end() ? nullptr : &*found;
}

const SwiftUIAppLifecycleSnapshot* SwiftUIAppLifecycleCoordinator::findLocked(
    ApplicationSessionID id) const {
    const auto found = std::find_if(
        applications_.begin(), applications_.end(),
        [&](const auto& application) { return application.sessionID == id; });
    return found == applications_.end() ? nullptr : &*found;
}

SwiftUISceneInstanceBinding* SwiftUIAppLifecycleCoordinator::findSceneBindingLocked(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID) {
    const auto found = std::find_if(
        sceneBindings_.begin(), sceneBindings_.end(),
        [&](const auto& binding) {
            return binding.sessionID == sessionID &&
                   binding.guestInstanceID == guestInstanceID;
        });
    return found == sceneBindings_.end() ? nullptr : &*found;
}

const SwiftUISceneInstanceBinding* SwiftUIAppLifecycleCoordinator::findSceneBindingLocked(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID) const {
    const auto found = std::find_if(
        sceneBindings_.begin(), sceneBindings_.end(),
        [&](const auto& binding) {
            return binding.sessionID == sessionID &&
                   binding.guestInstanceID == guestInstanceID;
        });
    return found == sceneBindings_.end() ? nullptr : &*found;
}

core::Status SwiftUIAppLifecycleCoordinator::attach(ApplicationSessionID sessionID) {
    const auto session = sessions_.session(sessionID);
    if (!session.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "cannot attach SwiftUI to a missing application session");
    }
    if (session->state == ApplicationSessionState::Terminated ||
        session->state == ApplicationSessionState::Failed) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot attach SwiftUI to a terminal application session");
    }

    std::lock_guard lock(mutex_);
    if (findLocked(sessionID) != nullptr) return core::Status::ok();

    SwiftUIAppLifecycleSnapshot snapshot;
    snapshot.sessionID = sessionID;
    snapshot.revision = 1;
    applications_.push_back(snapshot);
    return core::Status::ok();
}

core::Status SwiftUIAppLifecycleCoordinator::interceptAppMain(
    ApplicationSessionID sessionID,
    bool lifecycleBridgeAvailable,
    bool allowMosaicOwnership,
    SwiftUIAppMainOwnership& outOwnership) {
    const auto session = sessions_.session(sessionID);
    if (!session.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "SwiftUI App.main belongs to a missing application session");
    }
    if (session->state == ApplicationSessionState::Terminated ||
        session->state == ApplicationSessionState::Failed) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "SwiftUI App.main cannot enter a terminal application session");
    }

    SwiftUIAppMainOwnership ownership = SwiftUIAppMainOwnership::HostSwiftUIFallback;
    if (lifecycleBridgeAvailable && allowMosaicOwnership) {
        ownership = SwiftUIAppMainOwnership::MosaicManaged;
    }

    {
        std::lock_guard lock(mutex_);
        auto* application = findLocked(sessionID);
        if (application == nullptr) return missing(sessionID);
        application->appMainIntercepted = true;
        application->lifecycleBridgeAvailable = lifecycleBridgeAvailable;
        application->ownership = ownership;
        ++application->revision;
    }

    // The host fallback enters SwiftUI's platform event loop and normally does
    // not return until termination. Mark the existing session running before
    // transferring ownership; runner crash supervision remains authoritative if
    // the host bootstrap subsequently fails.
    if (ownership == SwiftUIAppMainOwnership::HostSwiftUIFallback &&
        session->state == ApplicationSessionState::Launching) {
        const auto status = sessions_.markRunning(sessionID);
        if (!status) return status;
    }

    outOwnership = ownership;
    return core::Status::ok();
}

core::Status SwiftUIAppLifecycleCoordinator::createScene(
    ApplicationSessionID sessionID,
    SwiftUISceneDescriptor descriptor,
    SwiftUISceneID& outSceneID) {
    {
        std::lock_guard lock(mutex_);
        const auto* application = findLocked(sessionID);
        if (application == nullptr) return missing(sessionID);
        if (!application->appMainIntercepted ||
            application->ownership != SwiftUIAppMainOwnership::MosaicManaged) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "SwiftUI scene creation requires Mosaic-managed App.main ownership");
        }
    }

    SwiftUISceneID sceneID = 0;
    auto status = scenes_.createScene(sessionID, std::move(descriptor), sceneID);
    if (!status) return status;

    const auto session = sessions_.session(sessionID);
    if (!session.has_value()) {
        (void)scenes_.closeScene(sceneID);
        return core::Status::error(core::StatusCode::NotFound,
                                   "application session disappeared during SwiftUI scene creation");
    }
    if (session->state == ApplicationSessionState::Launching) {
        status = sessions_.markRunning(sessionID);
        if (!status) {
            (void)scenes_.closeScene(sceneID);
            return status;
        }
    } else if (session->state != ApplicationSessionState::Running) {
        (void)scenes_.closeScene(sceneID);
        return core::Status::error(
            core::StatusCode::InvalidFormat,
            "SwiftUI cannot create a scene while the application session is inactive");
    }

    {
        std::lock_guard lock(mutex_);
        if (auto* application = findLocked(sessionID); application != nullptr) {
            ++application->revision;
        }
    }
    outSceneID = sceneID;
    return core::Status::ok();
}

core::Status SwiftUIAppLifecycleCoordinator::createSceneInstance(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID,
    SwiftUISceneDescriptor descriptor,
    SwiftUISceneID& outSceneID) {
    if (guestInstanceID == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "SwiftUI guest scene instance id must be non-zero");
    }
    {
        std::lock_guard lock(mutex_);
        if (findLocked(sessionID) == nullptr) return missing(sessionID);
        if (findSceneBindingLocked(sessionID, guestInstanceID) != nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "SwiftUI guest scene instance id is already bound");
        }
    }

    SwiftUISceneID sceneID = 0;
    auto status = createScene(sessionID, std::move(descriptor), sceneID);
    if (!status) return status;

    {
        std::lock_guard lock(mutex_);
        // The window was created without holding the lifecycle mutex. Recheck
        // the guest identity so two concurrent create events cannot alias one
        // transport token to competing WindowServer scenes.
        if (findSceneBindingLocked(sessionID, guestInstanceID) != nullptr) {
            (void)scenes_.closeScene(sceneID);
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "SwiftUI guest scene instance became bound concurrently");
        }
        sceneBindings_.push_back({sessionID, guestInstanceID, sceneID});
    }
    outSceneID = sceneID;
    return core::Status::ok();
}

core::Status SwiftUIAppLifecycleCoordinator::mutateSceneInstance(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID,
    windowserver::WindowMutation mutation) {
    SwiftUISceneID sceneID = 0;
    {
        std::lock_guard lock(mutex_);
        const auto* binding = findSceneBindingLocked(sessionID, guestInstanceID);
        if (binding == nullptr) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "SwiftUI guest scene instance is not bound");
        }
        sceneID = binding->sceneID;
    }

    const auto status = scenes_.mutateScene(sceneID, std::move(mutation));
    if (!status) return status;

    std::lock_guard lock(mutex_);
    if (auto* application = findLocked(sessionID); application != nullptr) {
        ++application->revision;
    }
    return core::Status::ok();
}

core::Status SwiftUIAppLifecycleCoordinator::closeSceneInstance(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID) {
    SwiftUISceneID sceneID = 0;
    {
        std::lock_guard lock(mutex_);
        const auto* binding = findSceneBindingLocked(sessionID, guestInstanceID);
        if (binding == nullptr) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "SwiftUI guest scene instance is not bound");
        }
        sceneID = binding->sceneID;
    }

    const auto status = scenes_.closeScene(sceneID);
    if (!status) return status;

    std::lock_guard lock(mutex_);
    sceneBindings_.erase(
        std::remove_if(sceneBindings_.begin(), sceneBindings_.end(),
                       [&](const auto& binding) {
            return binding.sessionID == sessionID &&
                   binding.guestInstanceID == guestInstanceID &&
                   binding.sceneID == sceneID;
        }),
        sceneBindings_.end());
    if (auto* application = findLocked(sessionID); application != nullptr) {
        ++application->revision;
    }
    return core::Status::ok();
}

std::optional<SwiftUISceneInstanceBinding> SwiftUIAppLifecycleCoordinator::sceneInstance(
    ApplicationSessionID sessionID,
    uint64_t guestInstanceID) const {
    std::lock_guard lock(mutex_);
    const auto* binding = findSceneBindingLocked(sessionID, guestInstanceID);
    return binding == nullptr
        ? std::nullopt
        : std::optional<SwiftUISceneInstanceBinding>(*binding);
}

core::Status SwiftUIAppLifecycleCoordinator::suspend(ApplicationSessionID sessionID) {
    {
        std::lock_guard lock(mutex_);
        if (findLocked(sessionID) == nullptr) return missing(sessionID);
    }
    return sessions_.suspend(sessionID);
}

core::Status SwiftUIAppLifecycleCoordinator::resume(ApplicationSessionID sessionID) {
    {
        std::lock_guard lock(mutex_);
        if (findLocked(sessionID) == nullptr) return missing(sessionID);
    }
    return sessions_.resume(sessionID);
}

core::Status SwiftUIAppLifecycleCoordinator::terminate(
    ApplicationSessionID sessionID,
    SessionTerminationMode mode) {
    {
        std::lock_guard lock(mutex_);
        if (findLocked(sessionID) == nullptr) return missing(sessionID);
    }

    const auto status = sessions_.terminate(sessionID, mode);
    if (!status) return status;

    const auto sceneStatus = scenes_.closeScenesForSession(sessionID);

    {
        std::lock_guard lock(mutex_);
        sceneBindings_.erase(
            std::remove_if(sceneBindings_.begin(), sceneBindings_.end(),
                           [&](const auto& binding) {
                return binding.sessionID == sessionID;
            }),
            sceneBindings_.end());
        if (auto* application = findLocked(sessionID); application != nullptr) {
            ++application->revision;
        }
    }
    return sceneStatus;
}

std::optional<SwiftUIAppLifecycleSnapshot> SwiftUIAppLifecycleCoordinator::snapshot(
    ApplicationSessionID sessionID) const {
    std::lock_guard lock(mutex_);
    const auto* application = findLocked(sessionID);
    return application == nullptr
        ? std::nullopt
        : std::optional<SwiftUIAppLifecycleSnapshot>(*application);
}

const char* swiftUIAppMainOwnershipName(SwiftUIAppMainOwnership ownership) noexcept {
    switch (ownership) {
        case SwiftUIAppMainOwnership::Undecided: return "undecided";
        case SwiftUIAppMainOwnership::HostSwiftUIFallback: return "host-swiftui-fallback";
        case SwiftUIAppMainOwnership::MosaicManaged: return "mosaic-managed";
    }
    return "unknown";
}

}  // namespace mosaic::runtime
