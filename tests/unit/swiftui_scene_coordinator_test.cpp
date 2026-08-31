/*
 * Mosaic — SwiftUI scene coordinator contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/SwiftUISceneCoordinator.h>

#include <iostream>

namespace {

int fail(const char* message) {
    std::cerr << "swiftui_scene_coordinator_test: " << message << '\n';
    return 1;
}

}  // namespace

int main() {
    using namespace mosaic;

    windowserver::WindowServer windowServer;
    windowserver::WorkspaceManager workspace(windowServer);
    if (!workspace.registerSession(7, "com.example.swiftui")) {
        return fail("could not register workspace session");
    }

    runtime::SwiftUISceneCoordinator scenes(windowServer, workspace);
    runtime::SwiftUISceneDescriptor main;
    main.semanticID = "main-window";
    main.kind = runtime::SwiftUISceneKind::WindowGroup;
    main.title = "SwiftUI Guest";
    main.initialFrame = {10.0, 20.0, 640.0, 480.0};
    main.visible = true;
    main.focused = true;

    runtime::SwiftUISceneID mainID = 0;
    if (!scenes.createScene(7, main, mainID) || mainID == 0) {
        return fail("could not create first SwiftUI scene");
    }
    const auto mainScene = scenes.scene(mainID);
    if (!mainScene.has_value()) return fail("created scene is not queryable");
    const auto window = windowServer.window(mainScene->windowID);
    if (!window.has_value() || !window->visible || !window->focused ||
        window->title != "SwiftUI Guest") {
        return fail("scene did not reuse WindowServer presentation state");
    }
    const auto owner = workspace.sessionForWindow(mainScene->windowID);
    if (!owner.has_value() || *owner != 7) {
        return fail("scene window was not attached to existing workspace backend");
    }

    runtime::SwiftUISceneDescriptor secondMain = main;
    secondMain.title = "SwiftUI Guest 2";
    secondMain.initialFrame = {80.0, 90.0, 640.0, 480.0};
    secondMain.focused = false;
    runtime::SwiftUISceneID secondMainID = 0;
    if (!scenes.createScene(7, secondMain, secondMainID) ||
        secondMainID == 0 || secondMainID == mainID) {
        return fail("WindowGroup did not create a second instance from one scene definition");
    }
    if (scenes.scenesForSemanticID(7, "main-window").size() != 2) {
        return fail("WindowGroup semantic id did not retain both active window instances");
    }
    const auto firstForGroup = scenes.sceneForSemanticID(7, "main-window");
    if (!firstForGroup.has_value() || *firstForGroup != mainID) {
        return fail("single-result compatibility lookup is not deterministic");
    }

    runtime::SwiftUISceneDescriptor settings;
    settings.semanticID = "settings";
    settings.kind = runtime::SwiftUISceneKind::Settings;
    settings.title = "Settings";
    settings.initialFrame = {40.0, 50.0, 520.0, 420.0};
    runtime::SwiftUISceneID settingsID = 0;
    if (!scenes.createScene(7, settings, settingsID)) {
        return fail("multi-window scene creation failed");
    }
    runtime::SwiftUISceneID duplicateSettingsID = 0;
    if (scenes.createScene(7, settings, duplicateSettingsID)) {
        return fail("Settings singleton scene allowed a duplicate instance");
    }
    if (scenes.scenesForSession(7).size() != 3) {
        return fail("SwiftUI scene definitions were flattened instead of mapping to windows");
    }

    if (!workspace.freezeSession(7)) return fail("could not freeze workspace session");
    const auto frozenMain = windowServer.window(mainScene->windowID);
    const auto frozenSecond = windowServer.window(scenes.scene(secondMainID)->windowID);
    const auto frozenSettings = windowServer.window(scenes.scene(settingsID)->windowID);
    if (!frozenMain.has_value() || !frozenSecond.has_value() || !frozenSettings.has_value() ||
        frozenMain->visible || frozenSecond->visible || frozenSettings->visible) {
        return fail("SwiftUI scenes bypassed WorkspaceManager freeze semantics");
    }
    if (scenes.activateScene(mainID)) {
        return fail("scene activation bypassed inactive workspace policy");
    }
    if (!workspace.showSession(7) || !scenes.activateScene(mainID)) {
        return fail("scene could not resume through existing workspace/window channels");
    }

    windowserver::WindowMutation rename;
    rename.title = "Renamed by Scene";
    if (!scenes.mutateScene(mainID, std::move(rename))) {
        return fail("scene mutation did not reach WindowServer");
    }
    if (windowServer.window(mainScene->windowID)->title != "Renamed by Scene") {
        return fail("scene coordinator shadowed title state instead of using WindowServer");
    }

    const auto settingsWindowID = frozenSettings->id;
    if (!scenes.closeScene(settingsID) || scenes.scene(settingsID).has_value()) {
        return fail("closing scene did not remove semantic identity");
    }
    if (windowServer.window(settingsWindowID).has_value()) {
        return fail("closing scene did not destroy the existing WindowServer window");
    }

    if (!scenes.closeScenesForSession(7) || !scenes.scenesForSession(7).empty()) {
        return fail("session scene teardown left SwiftUI state behind");
    }

    std::cout << "swiftui scene coordinator contracts: ok\n";
    return 0;
}
