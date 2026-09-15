/*
 * Mosaic — diagnostic session and window server contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent diagnostics, bounded input and authoritative window-state contracts.
 * Changelog:
 * - 2026-08-28: cover atomic window mutations and non-finite geometry rejection.
 * - 2026-08-28: cover focus promotion, snapshots, local input and reentrant handlers.
 * - 2026-08-27: initial diagnostics and window-server contracts.
 */
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

#include <unistd.h>

#include <mosaic/diagnostics/RunSession.h>
#include <mosaic/input/InputSubsystem.h>
#include <mosaic/windowserver/WindowServer.h>

#include "TestSupport.h"

int main() {
    using namespace mosaic;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-run-session-test-" + std::to_string(getpid()));
    diagnostics::RunSessionStore store(root.string());
    std::string sessionID;
    require(static_cast<bool>(store.begin({
        "", 0, "com.example.app", "sha256:test", "1.0", "iPadOS", "debug", "AOT", "generic", "AOT preparation"
    }, sessionID)), "run session starts with a unique id");
    require(static_cast<bool>(store.append(sessionID, "stdout", "hello")),
            "run session appends stdout without truncating metadata");
    require(static_cast<bool>(store.append(sessionID, "stderr", "warning")),
            "run session appends stderr");
    require(static_cast<bool>(store.finish(sessionID, diagnostics::RunOutcome::Succeeded, 0)),
            "run session persists the terminal outcome");
    require(store.list().size() == 1, "run session store lists immutable launches");
    std::string markdown;
    require(static_cast<bool>(store.exportMarkdown(sessionID, markdown)) &&
                markdown.find("hello") != std::string::npos &&
                markdown.find("Succeeded") != std::string::npos,
            "diagnostic bundle export includes metadata and events");

    // A partially written metadata file must not make diagnostics listing
    // throw or expose an unsafe session identity.
    {
        std::ofstream malformed(root / "broken.meta");
        malformed << "id=broken\nstarted_at_unix_ms=not-a-timestamp\n";
    }
    require(store.list().size() == 1,
            "diagnostics listing ignores malformed metadata safely");

    // The journal is a security boundary: a hostile replacement must not
    // redirect append traffic outside the session directory.
    const auto hostileRoot = root / "hostile-store";
    diagnostics::RunSessionStore hostileStore(hostileRoot.string());
    std::string hostileID;
    require(static_cast<bool>(hostileStore.begin({
        "hostile", 0, "com.example.hostile", "sha256:test", "1.0", "macOS", "audit", "native", "generic", "test"
    }, hostileID)), "hostile journal fixture starts normally");
    const auto outsideEvents = root / "outside-events.txt";
    { std::ofstream outside(outsideEvents); outside << "sentinel\n"; }
    std::filesystem::remove(hostileRoot / (hostileID + ".events"));
    std::filesystem::create_symlink(outsideEvents, hostileRoot / (hostileID + ".events"));
    require(!static_cast<bool>(hostileStore.append(hostileID, "stdout", "must-not-escape")),
            "journal append rejects a symlinked event log");
    std::ifstream outsideRead(outsideEvents);
    std::string outsideText((std::istreambuf_iterator<char>(outsideRead)),
                            std::istreambuf_iterator<char>());
    require(outsideText == "sentinel\n",
            "journal symlink rejection preserves the external target");

    const auto redirectedTarget = root / "redirected-target";
    std::filesystem::create_directories(redirectedTarget);
    const auto redirectedStorePath = root / "redirected-store";
    std::filesystem::create_directory_symlink(redirectedTarget, redirectedStorePath);
    diagnostics::RunSessionStore redirectedStore(redirectedStorePath.string());
    std::string redirectedID;
    require(!static_cast<bool>(redirectedStore.begin({
        "redirected", 0, "com.example.redirect", "sha256:test", "1.0", "macOS", "audit", "native", "generic", "test"
    }, redirectedID)), "journal root rejects directory symlink redirection");

    const std::string oversizedEvent(1024U * 1024U + 1U, 'x');
    require(!static_cast<bool>(store.append(sessionID, "stdout", oversizedEvent)),
            "journal bounds a single untrusted event record");

    input::InputSubsystem input;
    input.postEvent({input::EventType::PointerDown, input::PointerType::Touch, 5.0, 6.0});
    require(input.takePendingEvents().size() == 1 && input.pendingEvents() == 0,
            "input subsystem drains events for a window server consumer");

    // High-frequency motion must not grow without bound while a guest is
    // busy. The newest position is the only sample that matters once the
    // event loop catches up.
    input::InputSubsystem motion;
    for (size_t index = 0; index < 10000; ++index) {
        motion.postEvent({input::EventType::PointerMoved, input::PointerType::Touch,
                          static_cast<double>(index), 42.0});
    }
    const auto motionEvents = motion.takePendingEvents();
    require(motionEvents.size() == 1 && motionEvents.front().x == 9999.0,
            "input subsystem coalesces high-frequency pointer motion");

    // Discrete events remain bounded too, so a stalled guest cannot exhaust
    // the host process while preserving the most recent input.
    for (size_t index = 0; index < 5000; ++index) {
        motion.postEvent({input::EventType::KeyDown, input::PointerType::Mouse,
                          0.0, 0.0, static_cast<uint32_t>(index)});
    }
    require(motion.pendingEvents() == 4096,
            "input subsystem bounds queued discrete events");
    const auto discreteEvents = motion.takePendingEvents();
    require(!discreteEvents.empty() && discreteEvents.back().keyCode == 4999,
            "input subsystem keeps the newest discrete input");

    windowserver::WindowServer server;
    const auto back = server.createWindow("Back", {0, 0, 400, 300});
    const auto front = server.createWindow("Front", {100, 50, 400, 300});
    const auto initialRevision = server.snapshot().revision;
    require(static_cast<bool>(server.setVisible(back, true)) &&
                static_cast<bool>(server.setVisible(front, true)) &&
                static_cast<bool>(server.focusWindow(front)),
            "window server manages visibility and focus");
    require(server.snapshot().revision > initialRevision &&
                server.focusedWindow().value_or(0) == front,
            "window server snapshots expose monotonic state revisions and focus");
    require(server.hitTest(150, 100).value_or(0) == front,
            "window server hit-tests the topmost visible window");

    input::InputEvent key{input::EventType::KeyDown, input::PointerType::Mouse};
    bool routed = false;
    require(server.routeInput(key, [&](windowserver::WindowID id, const auto&) {
                routed = id == front;
            }) && routed,
            "window server routes keyboard input to the focused window");

    input::InputEvent pointer{input::EventType::PointerDown,
                              input::PointerType::Mouse, 150.0, 100.0};
    bool localized = false;
    require(server.routeInput(pointer, [&](windowserver::WindowID id, const auto& event) {
                localized = id == front && event.x == 50.0 && event.y == 50.0;
            }) && localized && pointer.x == 150.0 && pointer.y == 100.0,
            "window server converts pointer input to local coordinates without mutating the source event");

    require(static_cast<bool>(server.setVisible(front, false)) &&
                server.focusedWindow().value_or(0) == back &&
                server.window(back).has_value() && server.window(back)->focused,
            "hiding the focused window promotes the topmost visible replacement");
    routed = false;
    require(server.routeInput(key, [&](windowserver::WindowID id, const auto&) {
                routed = id == back;
            }) && routed,
            "keyboard routing follows focus promotion after a window is hidden");

    require(static_cast<bool>(server.setVisible(front, true)) &&
                static_cast<bool>(server.focusWindow(front)) &&
                static_cast<bool>(server.destroyWindow(front)) &&
                server.focusedWindow().value_or(0) == back,
            "destroying the focused window transfers focus instead of leaving stale ownership");

    // The callback executes outside the server mutex. A synchronous guest
    // action may therefore hide/close its own window without deadlocking the
    // routing path.
    input::InputEvent reentrantPointer{input::EventType::PointerDown,
                                       input::PointerType::Touch, 10.0, 10.0};
    bool mutatedFromCallback = false;
    require(server.routeInput(reentrantPointer, [&](windowserver::WindowID id, const auto&) {
                mutatedFromCallback = id == back &&
                    static_cast<bool>(server.setVisible(id, false));
            }) && mutatedFromCallback && !server.window(back)->visible &&
                !server.focusedWindow().has_value(),
            "input handlers may safely mutate window state without lock reentrancy");

    windowserver::WindowServer boundaryServer;
    const auto left = boundaryServer.createWindow("Left", {0, 0, 100, 100});
    const auto right = boundaryServer.createWindow("Right", {100, 0, 100, 100});
    require(static_cast<bool>(boundaryServer.setVisible(left, true)) &&
                static_cast<bool>(boundaryServer.setVisible(right, true)) &&
                boundaryServer.hitTest(99.999, 50).value_or(0) == left &&
                boundaryServer.hitTest(100, 50).value_or(0) == right &&
                !boundaryServer.hitTest(200, 50).has_value(),
            "window hit testing uses half-open bounds at shared edges");

    const auto beforeTitleRevision = boundaryServer.snapshot().revision;
    require(static_cast<bool>(boundaryServer.setTitle(right, "Renamed")) &&
                boundaryServer.window(right)->title == "Renamed" &&
                boundaryServer.snapshot().revision > beforeTitleRevision,
            "window metadata mutations are authoritative and revisioned");

    // A presenter-facing logical change often updates several properties at
    // once. It must publish one coherent revision, not a sequence of
    // intermediate states that UIKit could render independently.
    windowserver::WindowServer transactionServer;
    const auto transactional = transactionServer.createWindow("Initial", {0, 0, 10, 10});
    const auto beforeMutation = transactionServer.snapshot().revision;
    windowserver::WindowMutation mutation;
    mutation.title = "Ready";
    mutation.frame = windowserver::WindowFrame{20, 30, 640, 480};
    mutation.visible = true;
    mutation.focused = true;
    mutation.fullscreen = true;
    require(static_cast<bool>(transactionServer.mutateWindow(transactional, std::move(mutation))),
            "multi-property window mutation succeeds atomically");
    const auto afterMutation = transactionServer.snapshot();
    require(afterMutation.revision == beforeMutation + 1 &&
                afterMutation.focusedWindow.value_or(0) == transactional &&
                afterMutation.windows.size() == 1 &&
                afterMutation.windows.front().title == "Ready" &&
                afterMutation.windows.front().frame.width == 640 &&
                afterMutation.windows.front().visible &&
                afterMutation.windows.front().fullscreen,
            "logical window mutation produces one coherent presenter revision");

    const auto stableRevision = afterMutation.revision;
    const auto stableWindow = transactionServer.window(transactional).value();
    windowserver::WindowMutation invalidGeometry;
    invalidGeometry.title = "Must not leak";
    invalidGeometry.frame = windowserver::WindowFrame{
        0, 0, std::numeric_limits<double>::quiet_NaN(), 100};
    require(!static_cast<bool>(transactionServer.mutateWindow(
                transactional, std::move(invalidGeometry))) &&
                transactionServer.snapshot().revision == stableRevision &&
                transactionServer.window(transactional)->title == stableWindow.title,
            "invalid geometry fails before any mutation becomes visible");

    windowserver::WindowMutation contradictory;
    contradictory.visible = false;
    contradictory.focused = true;
    require(!static_cast<bool>(transactionServer.mutateWindow(
                transactional, std::move(contradictory))) &&
                transactionServer.snapshot().revision == stableRevision,
            "contradictory focus/visibility transaction fails atomically");

    require(transactionServer.createWindow(
                "Invalid", {0, 0, std::numeric_limits<double>::infinity(), 20}) == 0 &&
                !transactionServer.hitTest(std::numeric_limits<double>::quiet_NaN(), 0).has_value(),
            "non-finite window geometry and input coordinates fail closed");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "mosaic diagnostics and window server tests passed\n";
    return 0;
}
