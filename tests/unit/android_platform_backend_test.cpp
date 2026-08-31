/*
 * Mosaic — Android platform backend contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies that Android runtime services terminate in Mosaic's existing
 *         VFS/sandbox/process/window-server/graphics substrate instead of parallel code.
 * Changelog:
 * - 2026-08-31: prove first Activity resolves NativeMetal + IOSurface through Mosaic graphics.
 * - 2026-08-31: require host WindowServer injection and existing IOSurface presentation policy.
 * - 2026-08-31: verify Android surface publication uses generic window protocol.
 * - 2026-08-31: initial backend reuse and window routing contracts.
 */
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

#include <unistd.h>

#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/GuestWindowProtocol.h>
#include <mosaic/graphics/PresentationBridge.h>

#include "TestSupport.h"

int main() {
    using namespace mosaic;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-android-backend-test-" + std::to_string(getpid()));
    const auto packageRoot = root / "package";
    const auto systemRoot = root / "system";
    std::filesystem::create_directories(packageRoot);
    std::filesystem::create_directories(systemRoot / "bin");

    auto transport = std::make_shared<process::ProcessTransport>();
    windowserver::WindowServer sharedWindowServer;
    android::MosaicAndroidBackendConfig config;
    config.storageRoot = (root / "containers").string();
    config.packageName = "com.example.mosaic.android";
    config.packageRoot = packageRoot.string();
    config.transport = transport;
    config.windowServer = &sharedWindowServer;
    config.systemMounts.push_back({"/system", systemRoot.string(), true});

    android::MosaicAndroidBackend backend;
    require(static_cast<bool>(android::MosaicAndroidBackend::create(std::move(config), backend)),
            "Android backend composes Mosaic core services");
    require(backend.windowServer() == &sharedWindowServer && !backend.ownsWindowServer(),
            "production-style Android backend reuses the host Mosaic WindowServer instance");
    require(backend.platformGraphicsSelection() == nullptr,
            "Android graphics pipeline remains lazy until UI becomes presentable");

    std::string resolved;
    const std::string package = "com.example.mosaic.android";
    require(static_cast<bool>(backend.resolvePath(
                "/data/user/0/" + package + "/files/state.db",
                process::SandboxAccess::Write, resolved)) &&
                resolved.starts_with(backend.container().layout().home),
            "Android credential-protected files reuse the Mosaic application container");

    require(static_cast<bool>(backend.resolvePath(
                "/data/user/0/" + package + "/cache/render.bin",
                process::SandboxAccess::Write, resolved)) &&
                resolved.starts_with(backend.container().layout().caches),
            "Android cache paths reuse Mosaic's dedicated cache root");

    require(static_cast<bool>(backend.resolvePath(
                "/data/user_de/0/" + package + "/prefs.xml",
                process::SandboxAccess::Write, resolved)) &&
                resolved.starts_with(backend.container().layout().home),
            "Android device-protected storage remains inside the existing writable sandbox");

    require(static_cast<bool>(backend.resolvePath(
                "/storage/emulated/0/Android/data/" + package + "/files/document.bin",
                process::SandboxAccess::Write, resolved)) &&
                resolved.starts_with(backend.container().layout().documents),
            "Android app-scoped external storage maps onto Mosaic documents storage");

    require(static_cast<bool>(backend.resolvePath(
                "/system/bin/app_process64", process::SandboxAccess::Read, resolved)) &&
                resolved.starts_with(systemRoot.string()),
            "Android system namespace reuses VFS read-only mounts");
    require(static_cast<bool>(backend.resolvePath(
                "/system/bin/app_process64", process::SandboxAccess::Execute, resolved)),
            "explicit Android runtime roots can be executable through the existing sandbox policy");
    require(!static_cast<bool>(backend.resolvePath(
                "/system/bin/app_process64", process::SandboxAccess::Write, resolved)),
            "Android system mounts remain write-protected by Mosaic SandboxPolicy");
    require(!static_cast<bool>(backend.resolvePath(
                "/data/user/0/" + package + "/../victim/secret",
                process::SandboxAccess::Read, resolved)),
            "Android path traversal fails closed before VFS translation");

    require(backend.writeLog(android::AndroidLogPriority::Info, "ActivityTaskManager", "started") ==
                process::ProcessIOStatus::Accepted,
            "Android logging reuses ProcessTransport");
    const auto logChunk = transport->takeOutputChunk(4096);
    require(logChunk.has_value() && logChunk->stream == process::ProcessStream::Stdout &&
                logChunk->data.find("I/ActivityTaskManager: started") != std::string::npos,
            "Android log priority and tag survive Mosaic process transport");

    require(transport->sendSignal(process::ProcessSignal::Interrupt) ==
                process::ProcessIOStatus::Accepted &&
                backend.takeSignals(1).size() == 1,
            "Android runtime signals reuse ProcessTransport queues");

#if defined(__APPLE__)
    graphics::PresentationRequirements presentationRequirements;
    presentationRequirements.requireGPU = true;
    presentationRequirements.requireCrossProcess = true;
    presentationRequirements.preferZeroCopy = true;
    presentationRequirements.preferLowLatency = true;
    presentationRequirements.allowCPUReadback = false;
    presentationRequirements.allowHeadless = false;
    const auto presentation = graphics::PresentationBridge::selectTransport(
        presentationRequirements);
    require(presentation.has_value() &&
                *presentation == graphics::PresentationTransport::IOSurface,
            "Android cross-process GPU presentation reuses Mosaic IOSurface transport");
#endif

    const auto activity = backend.createWindow("MainActivity", {20, 30, 640, 480});
    require(activity != 0, "Android Activity creates a Mosaic WindowServer window");
    require(sharedWindowServer.window(activity).has_value(),
            "Android-created window is immediately visible in the injected host WindowServer");

#if defined(__APPLE__)
    const auto* platformGraphics = backend.platformGraphicsSelection();
    require(platformGraphics != nullptr && platformGraphics->hardwareAccelerated &&
                platformGraphics->metalBacked && platformGraphics->backendName == "metal" &&
                platformGraphics->presentationName == "iosurface",
            "first Android Activity resolves Mosaic NativeMetal plus IOSurface presentation");
#endif

    windowserver::WindowMutation activityState;
    activityState.visible = true;
    activityState.focused = true;
    require(static_cast<bool>(backend.mutateWindow(activity, std::move(activityState))),
            "Android Activity visibility/focus is one WindowServer transaction");

    const auto snapshot = sharedWindowServer.snapshot();
    require(snapshot.windows.size() == 1 &&
                snapshot.focusedWindow.value_or(0) == activity &&
                snapshot.windows.front().title == "MainActivity" &&
                snapshot.windows.front().frame.width == 640,
            "Android presenter observes authoritative shared Mosaic window state");

    input::InputEvent pointer{input::EventType::PointerDown,
                              input::PointerType::Touch, 120.0, 130.0};
    bool routed = false;
    require(backend.routeWindowInput(pointer,
                [&](windowserver::WindowID id, const input::InputEvent& local) {
                    routed = id == activity && local.x == 100.0 && local.y == 100.0;
                }) && routed,
            "Android pointer delivery reuses WindowServer hit testing and local coordinates");

    input::InputEvent key{input::EventType::KeyDown, input::PointerType::Touch};
    routed = false;
    require(backend.routeWindowInput(key,
                [&](windowserver::WindowID id, const input::InputEvent&) {
                    routed = id == activity;
                }) && routed,
            "Android keyboard delivery follows Mosaic WindowServer focus");

    android::AndroidWindowSurface surface;
    surface.surfaceID = 77;
    surface.surfaceWidth = 1280;
    surface.surfaceHeight = 960;
    surface.inputKey = "slot0-gen1";
    surface.windowID = activity;
    surface.screenWidth = 1194;
    surface.screenHeight = 834;
    require(backend.publishWindowSurface(surface) == process::ProcessIOStatus::Accepted,
            "Android backing surface publishes through Mosaic process transport");

    const auto surfaceChunk = transport->takeOutputChunk(4096);
    core::GuestWindowSurfaceUpdate published;
    require(surfaceChunk.has_value() &&
                surfaceChunk->stream == process::ProcessStream::Stdout &&
                core::decodeGuestWindowSurfaceLine(surfaceChunk->data, published) &&
                published.surfaceID == surface.surfaceID &&
                published.windowID == activity &&
                published.x == 20 && published.y == 30 &&
                published.width == 640 && published.height == 480 &&
                published.visible && published.alive && published.zOrder > 0,
            "surface record derives geometry/visibility/z-order from shared Mosaic WindowServer");

    android::AndroidWindowSurface forged = surface;
    forged.inputKey = "invalid,key";
    require(backend.publishWindowSurface(forged) == process::ProcessIOStatus::Invalid,
            "Android surface protocol rejects unsafe transport tokens");

    android::AndroidWindowSurface missing = surface;
    missing.windowID = activity + 1000;
    require(backend.publishWindowSurface(missing) == process::ProcessIOStatus::Invalid,
            "Android cannot publish a surface for a window absent from WindowServer");

    require(static_cast<bool>(backend.destroyWindow(activity)) &&
                sharedWindowServer.snapshot().windows.empty(),
            "Android Activity destruction removes authoritative shared Mosaic window state");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "mosaic Android platform backend tests passed\n";
    return 0;
}
