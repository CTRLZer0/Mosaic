/*
 * Mosaic — Android runtime session contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies package/session composition, launcher lifecycle identity,
 *         generic surface publication and ProcessTransport backpressure.
 * Changelog:
 * - 2026-08-31: align cached fixture with launcher class/lifecycle preflight.
 * - 2026-08-31: initial runtime-session contracts.
 */
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/core/GuestWindowProtocol.h>

#include "TestSupport.h"

namespace {

mosaic::android::AndroidPreparedPackage preparedPackage() {
    using namespace mosaic::android;

    AndroidPreparedPackage package;
    package.launch.apkPath = "/virtual/example.apk";
    package.launch.packageName = "com.example.mosaic.runtime";
    package.launch.componentName = "com.example.mosaic.runtime.MainActivity";
    package.launch.targetActivity = "com.example.mosaic.runtime.MainActivity";
    package.launch.minSdk = 26;
    package.launch.targetSdk = 35;
    package.launch.dexEntries = {"classes.dex"};

    AndroidPreparedDex dex;
    dex.entryName = "classes.dex";
    dex.info.version = "039";
    dex.info.fileSize = 0x70;
    dex.info.checksumVerified = true;
    package.dexFiles.push_back(std::move(dex));

    package.launcherClassDescriptor = "Lcom/example/mosaic/runtime/MainActivity;";
    package.launcherClass.dexEntryName = "classes.dex";
    package.launcherClass.definition.classIndex = 0;
    package.launcherClass.definition.accessFlags = 1;
    package.launcherClass.definition.classDataOffset = 1;
    package.launcherClass.definition.descriptor = package.launcherClassDescriptor;
    package.launcherClass.definition.superclassDescriptor = "Landroid/app/Activity;";
    return package;
}

mosaic::android::AndroidRuntimeSessionConfig sessionConfig(
    const std::filesystem::path& root,
    const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    mosaic::android::AndroidRuntimeSessionConfig config;
    config.backend.storageRoot = (root / "containers").string();
    config.backend.packageRoot = (root / "package").string();
    config.backend.transport = transport;
    config.inputKey = "android-session-test";
    config.screenWidth = 1024;
    config.screenHeight = 768;
    return config;
}

std::vector<mosaic::core::GuestWindowSurfaceUpdate> drainWindowUpdates(
    const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    std::vector<mosaic::core::GuestWindowSurfaceUpdate> updates;
    for (const auto& chunk : transport->takeOutput(1024 * 1024)) {
        if (chunk.stream != mosaic::process::ProcessStream::Stdout) continue;
        size_t offset = 0;
        while (offset < chunk.data.size()) {
            const size_t newline = chunk.data.find('\n', offset);
            const size_t length = newline == std::string::npos
                ? chunk.data.size() - offset : newline - offset + 1;
            const std::string_view line(chunk.data.data() + offset, length);
            mosaic::core::GuestWindowSurfaceUpdate update;
            if (mosaic::core::decodeGuestWindowSurfaceLine(line, update)) {
                updates.push_back(std::move(update));
            }
            if (newline == std::string::npos) break;
            offset = newline + 1;
        }
    }
    return updates;
}

}  // namespace

int main() {
    using namespace mosaic;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-android-runtime-session-test-" + std::to_string(getpid()));
    std::filesystem::create_directories(root / "package");

    auto transport = std::make_shared<process::ProcessTransport>();
    android::AndroidRuntimeSession session;
    auto status = android::AndroidRuntimeSession::create(
        preparedPackage(), sessionConfig(root, transport), session);
    require(static_cast<bool>(status),
            "validated Android package composes a Mosaic runtime session");
    require(session.state() == android::AndroidRuntimeSessionState::Prepared &&
                session.backend() != nullptr && session.launcherWindow() == nullptr,
            "preflight allocates platform services without prematurely creating a window");

    status = session.launch();
    require(static_cast<bool>(status) &&
                session.state() == android::AndroidRuntimeSessionState::Foreground &&
                session.launcherWindow() != nullptr,
            "launch creates and resumes the launcher Activity");
    const auto firstWindowID = session.launcherWindow()->windowID();
    require(firstWindowID != 0, "launcher receives one stable WindowServer identity");

    auto snapshot = session.backend()->windowSnapshot();
    require(snapshot.windows.size() == 1 &&
                snapshot.focusedWindow.value_or(0) == firstWindowID &&
                snapshot.windows.front().visible &&
                snapshot.windows.front().frame.width == 1024.0 &&
                snapshot.windows.front().frame.height == 768.0,
            "launcher defaults to the logical Android display and WindowServer focus");

    auto updates = drainWindowUpdates(transport);
    require(updates.size() == 2 &&
                updates.front().windowID == firstWindowID &&
                updates.back().windowID == firstWindowID &&
                updates.back().alive && updates.back().visible,
            "start/resume publish generic guest-window metadata for one identity");

    status = session.presentLauncherSurface(77, 2048, 1536);
    require(static_cast<bool>(status), "launcher publishes an Android backing IOSurface");
    updates = drainWindowUpdates(transport);
    require(updates.size() == 1 && updates.front().surfaceID == 77 &&
                updates.front().surfaceWidth == 2048 &&
                updates.front().surfaceHeight == 1536 &&
                updates.front().windowID == firstWindowID,
            "surface publication reuses the runtime-neutral window wire contract");

    status = session.resizeLauncher({10.0, 20.0, 640.0, 480.0});
    require(static_cast<bool>(status), "launcher resize mutates authoritative WindowServer geometry");
    updates = drainWindowUpdates(transport);
    require(updates.size() == 1 && updates.front().x == 10 && updates.front().y == 20 &&
                updates.front().width == 640 && updates.front().height == 480,
            "host presentation metadata is derived from resized WindowServer state");

    android::AndroidRuntimeInputEvent pointerInput;
    pointerInput.event.type = input::EventType::PointerDown;
    pointerInput.event.pointer = input::PointerType::Touch;
    pointerInput.event.x = 25.0;
    pointerInput.event.y = 50.0;
    pointerInput.buttons = 1;
    pointerInput.button = 0;
    status = session.dispatchInput(std::move(pointerInput));
    require(static_cast<bool>(status), "runtime routes host pointer input through WindowServer");
    auto pendingInput = session.takePendingInputEvents();
    require(pendingInput.size() == 1 && pendingInput.front().windowID == firstWindowID &&
                pendingInput.front().event.x == 15.0 && pendingInput.front().event.y == 30.0 &&
                pendingInput.front().event.pointer == input::PointerType::Touch,
            "Android input queue receives window-local coordinates for the authoritative launcher");

    android::AndroidRuntimeInputEvent keyInput;
    keyInput.event.type = input::EventType::KeyDown;
    keyInput.event.keyCode = 36;
    keyInput.text = "\n";
    status = session.dispatchInput(std::move(keyInput));
    pendingInput = session.takePendingInputEvents();
    require(static_cast<bool>(status) && pendingInput.size() == 1 &&
                pendingInput.front().event.keyCode == 36 && pendingInput.front().text == "\n",
            "keyboard input preserves key identity and UTF-8 text for Android framework dispatch");

    status = session.stop();
    require(static_cast<bool>(status) &&
                session.state() == android::AndroidRuntimeSessionState::Background,
            "runtime stop drives resumed launcher through pause and stop");
    snapshot = session.backend()->windowSnapshot();
    require(snapshot.windows.size() == 1 && !snapshot.windows.front().visible &&
                !snapshot.focusedWindow.has_value(),
            "stopped launcher remains allocated but hidden and unfocused");
    drainWindowUpdates(transport);

    status = session.launch();
    require(static_cast<bool>(status) &&
                session.launcherWindow()->windowID() == firstWindowID &&
                session.state() == android::AndroidRuntimeSessionState::Foreground,
            "relaunch resumes the existing launcher identity instead of creating a parallel window");
    drainWindowUpdates(transport);

    status = session.terminate();
    require(static_cast<bool>(status) &&
                session.state() == android::AndroidRuntimeSessionState::Terminated &&
                session.backend() == nullptr && session.launcherWindow() == nullptr,
            "termination retires launcher state and releases platform backend resources");
    updates = drainWindowUpdates(transport);
    require(!updates.empty() && !updates.back().alive &&
                updates.back().windowID == firstWindowID,
            "termination publishes a final dead-window tombstone before teardown");

    // The package/backend identity is a security boundary and must not be
    // caller-overridable after manifest preflight.
    auto mismatch = sessionConfig(root, std::make_shared<process::ProcessTransport>());
    mismatch.backend.packageName = "com.example.other";
    android::AndroidRuntimeSession mismatchSession;
    status = android::AndroidRuntimeSession::create(
        preparedPackage(), std::move(mismatch), mismatchSession);
    require(!static_cast<bool>(status) && status.code == core::StatusCode::InvalidFormat,
            "runtime rejects a backend container identity that disagrees with manifest package");

    auto staleLauncher = preparedPackage();
    staleLauncher.launcherClass.definition.descriptor = "Lcom/example/StaleActivity;";
    android::AndroidRuntimeSession staleSession;
    status = android::AndroidRuntimeSession::create(
        std::move(staleLauncher),
        sessionConfig(root, std::make_shared<process::ProcessTransport>()), staleSession);
    require(!static_cast<bool>(status) && status.code == core::StatusCode::InvalidFormat,
            "runtime rejects cached launcher metadata that no longer matches the manifest");

    auto missingDexOwner = preparedPackage();
    missingDexOwner.launcherClass.dexEntryName = "classes9.dex";
    android::AndroidRuntimeSession missingDexSession;
    status = android::AndroidRuntimeSession::create(
        std::move(missingDexOwner),
        sessionConfig(root, std::make_shared<process::ProcessTransport>()), missingDexSession);
    require(!static_cast<bool>(status) && status.code == core::StatusCode::InvalidFormat,
            "runtime rejects launcher ownership outside the validated DEX set");

    // Saturated output must not roll back the WindowServer transition. This is
    // the same invariant used by AndroidActivityWindowSession directly.
    process::ProcessTransportLimits tinyLimits;
    tinyLimits.maxOutputBytes = 8;
    auto saturatedTransport = std::make_shared<process::ProcessTransport>(tinyLimits);
    android::AndroidRuntimeSession saturated;
    status = android::AndroidRuntimeSession::create(
        preparedPackage(), sessionConfig(root, saturatedTransport), saturated);
    require(static_cast<bool>(status), "backpressure test runtime composes normally");
    status = saturated.launch();
    require(!static_cast<bool>(status) && saturated.launcherWindow() != nullptr &&
                saturated.launcherWindow()->state() == android::AndroidActivityWindowState::Started &&
                saturated.presentationDirty(),
            "host backpressure leaves launcher logically started and presentation dirty");
    const auto saturatedSnapshot = saturated.backend()->windowSnapshot();
    require(saturatedSnapshot.windows.size() == 1 && saturatedSnapshot.windows.front().visible,
            "WindowServer remains authoritative even when the host wire queue is full");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "mosaic Android runtime session tests passed\n";
    return 0;
}
