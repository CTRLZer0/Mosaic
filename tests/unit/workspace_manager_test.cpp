/*
 * Mosaic — multi-application workspace tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/windowserver/WorkspaceManager.h>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "workspace manager failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::windowserver;

    WindowServer server;
    WorkspaceManager workspace(server);
    require(static_cast<bool>(workspace.registerSession(1, "com.example.Editor")),
            "first app session registers");
    require(static_cast<bool>(workspace.registerSession(2, "com.example.Terminal")),
            "second app session registers concurrently");

    const auto editor = server.createWindow("Editor", {0, 0, 500, 500});
    const auto palette = server.createWindow("Palette", {510, 0, 180, 300});
    const auto terminal = server.createWindow("Terminal", {120, 80, 520, 400});
    require(editor && palette && terminal, "test windows are created");
    require(static_cast<bool>(server.setVisible(editor, true)) &&
                static_cast<bool>(server.setVisible(palette, true)) &&
                static_cast<bool>(server.setVisible(terminal, true)),
            "all application windows can be visible at once");
    require(static_cast<bool>(workspace.attachWindow(1, editor)) &&
                static_cast<bool>(workspace.attachWindow(1, palette)) &&
                static_cast<bool>(workspace.attachWindow(2, terminal)),
            "windows are grouped by application session");

    require(static_cast<bool>(workspace.minimizeSession(1)),
            "running app can be minimized without suspending it");
    require(workspace.session(1)->presentation == SessionPresentationState::Minimized,
            "minimization is exposed as its own presentation state");
    require(!server.window(editor)->visible && !server.window(palette)->visible &&
                server.window(terminal)->visible,
            "minimizing one app leaves peer applications visible");
    require(static_cast<bool>(workspace.showSession(1)),
            "minimized app can restore its previous windows");
    require(server.window(editor)->visible && server.window(palette)->visible,
            "restoring a minimized app restores only its prior visible windows");

    require(static_cast<bool>(workspace.freezeSession(1)),
            "suspended app can freeze its presentation");
    require(!server.window(editor)->visible && !server.window(palette)->visible &&
                server.window(terminal)->visible,
            "freezing one app does not hide another app");
    require(static_cast<bool>(workspace.showSession(1)),
            "frozen app presentation can be restored");
    require(server.window(editor)->visible && server.window(palette)->visible &&
                server.window(terminal)->visible,
            "only previously visible windows are restored");

    require(static_cast<bool>(workspace.focusSession(1)),
            "workspace can activate one app without hiding peers");
    const auto focused = server.focusedWindow();
    require(focused.has_value() && (*focused == editor || *focused == palette),
            "focus remains owned by a visible window in the selected app");

    require(static_cast<bool>(workspace.unregisterSession(1, true)),
            "session teardown closes all of its windows");
    require(!server.window(editor).has_value() && !server.window(palette).has_value() &&
                server.window(terminal).has_value(),
            "closing one application leaves other applications intact");

    std::cout << "mosaic workspace manager tests passed\n";
    return 0;
}
