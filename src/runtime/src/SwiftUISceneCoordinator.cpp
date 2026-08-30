/*
 * Mosaic — SwiftUI guest scene coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: semantic Scene identity translated to WorkspaceManager/WindowServer.
 * Changelog:
 * - 2026-08-30: preserve multi-instance WindowGroup/Document semantics.
 * - 2026-08-30: initial multi-window scene coordination.
 */
#include <mosaic/runtime/SwiftUISceneCoordinator.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace mosaic::runtime {
namespace {

auto findScene(std::vector<SwiftUISceneSnapshot>& scenes, SwiftUISceneID id) {
    return std::find_if(scenes.begin(), scenes.end(), [id](const auto& scene) {
        return scene.id == id;
    });
}

auto findScene(const std::vector<SwiftUISceneSnapshot>& scenes, SwiftUISceneID id) {
    return std::find_if(scenes.begin(), scenes.end(), [id](const auto& scene) {
        return scene.id == id;
    });
}

bool singletonSceneKind(SwiftUISceneKind kind) noexcept {
    return kind == SwiftUISceneKind::Window || kind == SwiftUISceneKind::Settings;
}

core::Status validateSemanticInstance(
    const std::vector<SwiftUISceneSnapshot>& scenes,
    windowserver::WorkspaceSessionID sessionID,
    std::string_view semanticID,
    SwiftUISceneKind kind) {
    for (const auto& scene : scenes) {
        if (scene.sessionID != sessionID || scene.semanticID != semanticID) continue;
        if (scene.kind != kind) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "SwiftUI scene semantic id is already bound to a different scene kind");
        }
        if (singletonSceneKind(kind)) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "singleton SwiftUI scene is already active in this session");
        }
    }
    return core::Status::ok();
}

}  // namespace

core::Status SwiftUISceneCoordinator::missing(SwiftUISceneID id) {
    return core::Status::error(core::StatusCode::NotFound,
                               "SwiftUI scene does not exist: " + std::to_string(id));
}

core::Status SwiftUISceneCoordinator::createScene(
    windowserver::WorkspaceSessionID sessionID,
    SwiftUISceneDescriptor descriptor,
    SwiftUISceneID& outID) {
    outID = 0;
    if (sessionID == 0 || descriptor.semanticID.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "SwiftUI scene requires a session and semantic id");
    }
    if (descriptor.focused && !descriptor.visible) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "an initially focused SwiftUI scene must be visible");
    }

    const auto workspaceSession = workspace_.session(sessionID);
    if (!workspaceSession.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "SwiftUI scene workspace session is not registered");
    }

    SwiftUISceneID id = 0;
    {
        std::lock_guard lock(mutex_);
        const auto semanticStatus = validateSemanticInstance(
            scenes_, sessionID, descriptor.semanticID, descriptor.kind);
        if (!semanticStatus) return semanticStatus;
        if (nextID_ == 0 || nextID_ == std::numeric_limits<SwiftUISceneID>::max()) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "SwiftUI scene id counter exhausted");
        }
        id = nextID_++;
    }

    const auto windowID = windowServer_.createWindow(
        std::move(descriptor.title), descriptor.initialFrame);
    if (windowID == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "SwiftUI scene has invalid initial window geometry");
    }

    auto status = workspace_.attachWindow(sessionID, windowID);
    if (!status) {
        (void)windowServer_.destroyWindow(windowID);
        return status;
    }

    // WorkspaceManager owns inactive-session presentation. Never bypass a
    // minimized/hidden/frozen session merely because SwiftUI requested a scene
    // to be visible.
    if (workspaceSession->presentation ==
            windowserver::SessionPresentationState::Active &&
        descriptor.visible) {
        windowserver::WindowMutation mutation;
        mutation.visible = true;
        if (descriptor.focused) mutation.focused = true;
        status = windowServer_.mutateWindow(windowID, std::move(mutation));
        if (!status) {
            (void)workspace_.detachWindow(sessionID, windowID);
            (void)windowServer_.destroyWindow(windowID);
            return status;
        }
    }

    SwiftUISceneSnapshot snapshot;
    snapshot.id = id;
    snapshot.semanticID = std::move(descriptor.semanticID);
    snapshot.kind = descriptor.kind;
    snapshot.sessionID = sessionID;
    snapshot.windowID = windowID;
    {
        std::lock_guard lock(mutex_);
        // Recheck only the semantic constraints that can race while the window
        // is created. Multi-instance definitions intentionally pass here.
        const auto semanticStatus = validateSemanticInstance(
            scenes_, sessionID, snapshot.semanticID, snapshot.kind);
        if (!semanticStatus) {
            (void)workspace_.detachWindow(sessionID, windowID);
            (void)windowServer_.destroyWindow(windowID);
            return semanticStatus;
        }
        scenes_.push_back(snapshot);
    }
    outID = id;
    return core::Status::ok();
}

core::Status SwiftUISceneCoordinator::mutateScene(
    SwiftUISceneID id, windowserver::WindowMutation mutation) {
    windowserver::WindowID windowID = 0;
    {
        std::lock_guard lock(mutex_);
        const auto found = findScene(scenes_, id);
        if (found == scenes_.end()) return missing(id);
        windowID = found->windowID;
    }
    return windowServer_.mutateWindow(windowID, std::move(mutation));
}

core::Status SwiftUISceneCoordinator::activateScene(SwiftUISceneID id) {
    SwiftUISceneSnapshot snapshot;
    {
        std::lock_guard lock(mutex_);
        const auto found = findScene(scenes_, id);
        if (found == scenes_.end()) return missing(id);
        snapshot = *found;
    }

    const auto workspaceSession = workspace_.session(snapshot.sessionID);
    if (!workspaceSession.has_value()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "SwiftUI scene workspace session is missing");
    }
    if (workspaceSession->presentation !=
        windowserver::SessionPresentationState::Active) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "cannot activate a SwiftUI scene in an inactive workspace session");
    }

    windowserver::WindowMutation mutation;
    mutation.visible = true;
    mutation.focused = true;
    return windowServer_.mutateWindow(snapshot.windowID, std::move(mutation));
}

core::Status SwiftUISceneCoordinator::closeScene(SwiftUISceneID id) {
    SwiftUISceneSnapshot snapshot;
    {
        std::lock_guard lock(mutex_);
        const auto found = findScene(scenes_, id);
        if (found == scenes_.end()) return missing(id);
        snapshot = *found;
        scenes_.erase(found);
    }

    const auto detach = workspace_.detachWindow(snapshot.sessionID, snapshot.windowID);
    if (!detach && detach.code != core::StatusCode::NotFound) return detach;
    const auto destroy = windowServer_.destroyWindow(snapshot.windowID);
    if (!destroy && destroy.code != core::StatusCode::NotFound) return destroy;
    return core::Status::ok();
}

core::Status SwiftUISceneCoordinator::closeScenesForSession(
    windowserver::WorkspaceSessionID sessionID) {
    std::vector<SwiftUISceneID> ids;
    {
        std::lock_guard lock(mutex_);
        for (const auto& scene : scenes_) {
            if (scene.sessionID == sessionID) ids.push_back(scene.id);
        }
    }
    for (const auto id : ids) {
        const auto status = closeScene(id);
        if (!status && status.code != core::StatusCode::NotFound) return status;
    }
    return core::Status::ok();
}

std::optional<SwiftUISceneSnapshot> SwiftUISceneCoordinator::scene(
    SwiftUISceneID id) const {
    std::lock_guard lock(mutex_);
    const auto found = findScene(scenes_, id);
    return found == scenes_.end()
        ? std::nullopt : std::optional<SwiftUISceneSnapshot>(*found);
}

std::optional<SwiftUISceneID> SwiftUISceneCoordinator::sceneForSemanticID(
    windowserver::WorkspaceSessionID sessionID,
    std::string_view semanticID) const {
    const auto matches = scenesForSemanticID(sessionID, semanticID);
    return matches.empty() ? std::nullopt
                           : std::optional<SwiftUISceneID>(matches.front().id);
}

std::vector<SwiftUISceneSnapshot> SwiftUISceneCoordinator::scenesForSemanticID(
    windowserver::WorkspaceSessionID sessionID,
    std::string_view semanticID) const {
    std::vector<SwiftUISceneSnapshot> result;
    std::lock_guard lock(mutex_);
    for (const auto& scene : scenes_) {
        if (scene.sessionID == sessionID && scene.semanticID == semanticID) {
            result.push_back(scene);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.id < right.id;
    });
    return result;
}

std::vector<SwiftUISceneSnapshot> SwiftUISceneCoordinator::scenesForSession(
    windowserver::WorkspaceSessionID sessionID) const {
    std::vector<SwiftUISceneSnapshot> result;
    std::lock_guard lock(mutex_);
    for (const auto& scene : scenes_) {
        if (scene.sessionID == sessionID) result.push_back(scene);
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.id < right.id;
    });
    return result;
}

}  // namespace mosaic::runtime
