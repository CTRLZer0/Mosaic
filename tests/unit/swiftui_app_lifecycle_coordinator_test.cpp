/*
 * Mosaic — SwiftUI application lifecycle coordinator contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/SwiftUIAppLifecycleCoordinator.h>

#include <cstdlib>
#include <iostream>
#include <memory>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "swiftui app lifecycle failure: " << message << '\n';
        std::exit(1);
    }
}

class FakeBackend final : public mosaic::runtime::ApplicationSessionBackend {
public:
    mosaic::core::Status suspend(
        const mosaic::runtime::ApplicationSessionSnapshot&) override {
        ++suspendCount;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status resume(
        const mosaic::runtime::ApplicationSessionSnapshot&) override {
        ++resumeCount;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status hibernate(
        const mosaic::runtime::ApplicationSessionSnapshot&) override {
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status terminate(
        const mosaic::runtime::ApplicationSessionSnapshot&,
        mosaic::runtime::SessionTerminationMode) override {
        ++terminateCount;
        return mosaic::core::Status::ok();
    }

    int suspendCount = 0;
    int resumeCount = 0;
    int terminateCount = 0;
};

}  // namespace

int main() {
    using namespace mosaic::runtime;
    using namespace mosaic::windowserver;

    WindowServer windowServer;
    WorkspaceManager workspace(windowServer);
    auto backend = std::make_shared<FakeBackend>();
    ApplicationSessionManager sessions(workspace, backend);
    SwiftUISceneCoordinator scenes(windowServer, workspace);
    SwiftUIAppLifecycleCoordinator lifecycle(sessions, scenes);

    ApplicationSessionID fallbackSession = 0;
    require(static_cast<bool>(sessions.createSession(
                "com.example.FallbackSwiftUI", "/containers/fallback", fallbackSession)),
            "fallback application session was not created");
    require(static_cast<bool>(lifecycle.attach(fallbackSession)),
            "SwiftUI lifecycle did not attach to existing session");

    SwiftUIAppMainOwnership fallbackOwnership = SwiftUIAppMainOwnership::Undecided;
    require(static_cast<bool>(lifecycle.interceptAppMain(
                fallbackSession, false, true, fallbackOwnership)),
            "App.main fallback interception failed");
    require(fallbackOwnership == SwiftUIAppMainOwnership::HostSwiftUIFallback,
            "missing lifecycle bridge did not fail back to host SwiftUI");
    require(sessions.session(fallbackSession)->state == ApplicationSessionState::Running,
            "host SwiftUI fallback did not reuse ApplicationSessionManager state");
    const auto fallbackSnapshot = lifecycle.snapshot(fallbackSession);
    require(fallbackSnapshot.has_value() && fallbackSnapshot->appMainIntercepted &&
                !fallbackSnapshot->lifecycleBridgeAvailable &&
                fallbackSnapshot->ownership == SwiftUIAppMainOwnership::HostSwiftUIFallback,
            "fallback bootstrap state was not retained for diagnostics");

    ApplicationSessionID managedSession = 0;
    require(static_cast<bool>(sessions.createSession(
                "com.example.ManagedSwiftUI", "/containers/managed", managedSession)),
            "managed application session was not created");
    require(static_cast<bool>(lifecycle.attach(managedSession)),
            "managed SwiftUI lifecycle did not attach");

    SwiftUIAppMainOwnership managedOwnership = SwiftUIAppMainOwnership::Undecided;
    require(static_cast<bool>(lifecycle.interceptAppMain(
                managedSession, true, true, managedOwnership)),
            "managed App.main interception failed");
    require(managedOwnership == SwiftUIAppMainOwnership::MosaicManaged &&
                sessions.session(managedSession)->state == ApplicationSessionState::Launching,
            "Mosaic ownership marked the application running before a scene existed");

    SwiftUISceneDescriptor main;
    main.semanticID = "main-window";
    main.kind = SwiftUISceneKind::WindowGroup;
    main.title = "Managed SwiftUI";
    main.initialFrame = {40.0, 50.0, 720.0, 520.0};
    main.visible = true;
    main.focused = true;

    constexpr uint64_t kGuestMainInstance = 41;
    SwiftUISceneID mainSceneID = 0;
    require(static_cast<bool>(lifecycle.createSceneInstance(
                managedSession, kGuestMainInstance, main, mainSceneID)),
            "managed guest scene instance did not use the existing scene coordinator");
    const auto binding = lifecycle.sceneInstance(managedSession, kGuestMainInstance);
    require(binding.has_value() && binding->sceneID == mainSceneID &&
                binding->guestInstanceID == kGuestMainInstance,
            "guest scene token was not mapped to the authoritative SwiftUISceneID");
    SwiftUISceneID duplicateSceneID = 0;
    require(!static_cast<bool>(lifecycle.createSceneInstance(
                managedSession, kGuestMainInstance, main, duplicateSceneID)),
            "duplicate guest scene instance id was accepted");

    const auto mainScene = scenes.scene(mainSceneID);
    require(mainScene.has_value() &&
                sessions.session(managedSession)->state == ApplicationSessionState::Running,
            "first managed scene did not transition the shared application session to running");
    require(workspace.session(managedSession)->windows.size() == 1,
            "managed SwiftUI scene bypassed the existing workspace backend");

    WindowMutation mutation;
    mutation.frame = WindowFrame{120.0, 130.0, 800.0, 600.0};
    mutation.visible = true;
    mutation.focused = true;
    require(static_cast<bool>(lifecycle.mutateSceneInstance(
                managedSession, kGuestMainInstance, mutation)),
            "guest scene update did not route to SwiftUISceneCoordinator");
    const auto mutatedWindow = windowServer.window(mainScene->windowID);
    require(mutatedWindow.has_value() && mutatedWindow->frame.x == 120.0 &&
                mutatedWindow->frame.y == 130.0 && mutatedWindow->frame.width == 800.0 &&
                mutatedWindow->frame.height == 600.0,
            "guest scene mapping shadowed geometry instead of mutating WindowServer");

    SwiftUISceneDescriptor second = main;
    second.title = "Managed SwiftUI 2";
    second.initialFrame = {180.0, 190.0, 640.0, 480.0};
    second.focused = false;
    constexpr uint64_t kGuestSecondInstance = 42;
    SwiftUISceneID secondSceneID = 0;
    require(static_cast<bool>(lifecycle.createSceneInstance(
                managedSession, kGuestSecondInstance, second, secondSceneID)),
            "WindowGroup guest token did not create a second live instance");
    require(scenes.scenesForSemanticID(managedSession, "main-window").size() == 2,
            "guest instance mapping collapsed WindowGroup instances by semantic id");
    require(static_cast<bool>(lifecycle.closeSceneInstance(
                managedSession, kGuestSecondInstance)),
            "guest scene close did not route through SwiftUISceneCoordinator");
    require(!lifecycle.sceneInstance(managedSession, kGuestSecondInstance).has_value() &&
                !scenes.scene(secondSceneID).has_value(),
            "closed guest scene instance retained stale identity");

    require(static_cast<bool>(lifecycle.suspend(managedSession)) &&
                backend->suspendCount == 1 &&
                !windowServer.window(mainScene->windowID)->visible,
            "SwiftUI suspend did not reuse ApplicationSessionManager/workspace freeze");
    require(static_cast<bool>(lifecycle.resume(managedSession)) &&
                backend->resumeCount == 1 &&
                windowServer.window(mainScene->windowID)->visible,
            "SwiftUI resume did not reuse ApplicationSessionManager/workspace restore");

    require(static_cast<bool>(lifecycle.terminate(managedSession)) &&
                backend->terminateCount == 1 &&
                sessions.session(managedSession)->state == ApplicationSessionState::Terminated,
            "SwiftUI termination did not delegate to the shared lifecycle backend");
    require(scenes.scenesForSession(managedSession).empty() &&
                !lifecycle.sceneInstance(managedSession, kGuestMainInstance).has_value(),
            "SwiftUI semantic or guest scene identities survived application termination");

    std::cout << "mosaic SwiftUI application lifecycle coordinator tests passed\n";
    return 0;
}
