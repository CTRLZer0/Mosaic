/*
 * Mosaic — application lifecycle manager tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/ApplicationSessionManager.h>

#include <cstdlib>
#include <iostream>
#include <memory>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "application session failure: " << message << '\n';
        std::exit(1);
    }
}

class FakeBackend final : public mosaic::runtime::ApplicationSessionBackend {
public:
    mosaic::core::Status suspend(const mosaic::runtime::ApplicationSessionSnapshot& session) override {
        ++suspendCount;
        lastObservedState = session.state;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status resume(const mosaic::runtime::ApplicationSessionSnapshot& session) override {
        ++resumeCount;
        lastObservedState = session.state;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status hibernate(const mosaic::runtime::ApplicationSessionSnapshot& session) override {
        ++hibernateCount;
        lastObservedState = session.state;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status terminate(const mosaic::runtime::ApplicationSessionSnapshot& session,
                                   mosaic::runtime::SessionTerminationMode mode) override {
        ++terminateCount;
        lastObservedState = session.state;
        lastTerminationMode = mode;
        return mosaic::core::Status::ok();
    }

    int suspendCount = 0;
    int resumeCount = 0;
    int hibernateCount = 0;
    int terminateCount = 0;
    mosaic::runtime::ApplicationSessionState lastObservedState =
        mosaic::runtime::ApplicationSessionState::Failed;
    mosaic::runtime::SessionTerminationMode lastTerminationMode =
        mosaic::runtime::SessionTerminationMode::Force;
};

}  // namespace

int main() {
    using namespace mosaic::runtime;
    using namespace mosaic::windowserver;

    WindowServer windowServer;
    WorkspaceManager workspace(windowServer);
    auto backend = std::make_shared<FakeBackend>();
    ApplicationSessionManager sessions(workspace, backend);

    ApplicationSessionID editorSession = 0;
    require(static_cast<bool>(sessions.createSession(
                "com.example.Editor", "/containers/com.example.Editor/v1", editorSession)),
            "new application receives a lifecycle session");
    require(editorSession != 0 && static_cast<bool>(sessions.markRunning(editorSession)),
            "launched session becomes running");

    ApplicationSessionID duplicate = 0;
    require(!static_cast<bool>(sessions.createSession(
                "com.example.Editor", "/containers/com.example.Editor/v1", duplicate)),
            "one app cannot create competing live writers for one container");

    const auto window = windowServer.createWindow("Editor", {0, 0, 640, 480});
    require(window != 0 && static_cast<bool>(windowServer.setVisible(window, true)) &&
                static_cast<bool>(workspace.attachWindow(editorSession, window)),
            "session owns its guest window");

    require(static_cast<bool>(sessions.suspend(editorSession)),
            "running app can be suspended through the backend");
    require(backend->suspendCount == 1 && !windowServer.window(window)->visible &&
                sessions.session(editorSession)->state == ApplicationSessionState::Suspended,
            "suspend pauses execution state and freezes presentation");

    require(static_cast<bool>(sessions.resume(editorSession)),
            "suspended app can resume");
    require(backend->resumeCount == 1 &&
                backend->lastObservedState == ApplicationSessionState::Suspended &&
                windowServer.window(window)->visible,
            "resume backend can distinguish a live suspended process");

    require(static_cast<bool>(sessions.hibernate(editorSession)),
            "running app can create a cold hibernation checkpoint");
    require(backend->hibernateCount == 1 &&
                sessions.session(editorSession)->state == ApplicationSessionState::Hibernated &&
                !windowServer.window(window)->visible,
            "hibernated app remains registered but its live presentation is frozen");

    require(static_cast<bool>(sessions.resume(editorSession)),
            "cold hibernated app can be restored by the backend");
    require(backend->lastObservedState == ApplicationSessionState::Hibernated,
            "backend is told when resume requires cold restoration rather than unpausing");

    require(static_cast<bool>(sessions.terminate(editorSession)),
            "safe graceful termination succeeds");
    require(backend->terminateCount == 1 &&
                backend->lastTerminationMode == SessionTerminationMode::Graceful &&
                sessions.session(editorSession)->state == ApplicationSessionState::Terminated &&
                !windowServer.window(window).has_value(),
            "graceful close tears down only the terminated app's workspace");

    ApplicationSessionID relaunched = 0;
    require(static_cast<bool>(sessions.createSession(
                "com.example.Editor", "/containers/com.example.Editor/v1", relaunched)),
            "terminated application can be launched again against the same persistent container");

    std::cout << "mosaic application session manager tests passed\n";
    return 0;
}
