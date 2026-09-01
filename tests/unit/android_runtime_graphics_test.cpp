/*
 * Mosaic — Android runtime graphics integration contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies launcher WindowServer identity -> NativeMetal graphics target
 *         -> SurfaceSlot publication through AndroidRuntimeSession.
 * Changelog:
 * - 2026-08-31: initial root Activity graphics integration contract.
 */
#include <array>
#include <filesystem>
#include <memory>
#include <string>

#include <unistd.h>

#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include "TestSupport.h"

namespace {

mosaic::android::AndroidPreparedPackage preparedPackage() {
    using namespace mosaic::android;
    AndroidPreparedPackage package;
    package.launch.apkPath = "/virtual/graphics.apk";
    package.launch.packageName = "com.example.mosaic.graphics";
    package.launch.componentName = "com.example.mosaic.graphics.MainActivity";
    package.launch.targetActivity = "com.example.mosaic.graphics.MainActivity";
    package.launch.minSdk = 26;
    package.launch.targetSdk = 35;
    package.launch.dexEntries = {"classes.dex"};

    AndroidPreparedDex dex;
    dex.entryName = "classes.dex";
    dex.info.version = "039";
    dex.info.fileSize = 0x70;
    dex.info.checksumVerified = true;
    package.dexFiles.push_back(std::move(dex));

    package.launcherClassDescriptor = "Lcom/example/mosaic/graphics/MainActivity;";
    package.launcherClass.dexEntryName = "classes.dex";
    package.launcherClass.definition.classIndex = 0;
    package.launcherClass.definition.accessFlags = 1;
    package.launcherClass.definition.classDataOffset = 1;
    package.launcherClass.definition.descriptor = package.launcherClassDescriptor;
    package.launcherClass.definition.superclassDescriptor = "Landroid/app/Activity;";
    return package;
}

}  // namespace

int main() {
    using namespace mosaic;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-android-runtime-graphics-" + std::to_string(getpid()));
    const auto packageRoot = root / "package";
    const auto surfaceRoot = root / "surfaces";
    std::filesystem::create_directories(packageRoot);

    auto transport = std::make_shared<process::ProcessTransport>();
    windowserver::WindowServer sharedWindowServer;

    android::AndroidRuntimeSessionConfig config;
    config.backend.storageRoot = (root / "containers").string();
    config.backend.packageRoot = packageRoot.string();
    config.backend.surfaceSlotRoot = surfaceRoot.string();
    config.backend.transport = transport;
    config.backend.windowServer = &sharedWindowServer;
    config.inputKey = "runtime-graphics";
    config.screenWidth = 320;
    config.screenHeight = 240;

    android::AndroidRuntimeSession session;
    require(static_cast<bool>(android::AndroidRuntimeSession::create(
                preparedPackage(), std::move(config), session)),
            "graphics integration runtime composes over the shared WindowServer");
    require(static_cast<bool>(session.launch()),
            "graphics integration launcher reaches resumed state");
    const auto* window = session.launcherWindow();
    require(window != nullptr && window->windowID() != 0 &&
                sharedWindowServer.window(window->windowID()).has_value(),
            "runtime graphics begins from the launcher WindowServer identity");

    const std::array<uint8_t, 16> frame = {
        1, 2, 3, 255, 4, 5, 6, 255,
        7, 8, 9, 255, 10, 11, 12, 255,
    };
    require(static_cast<bool>(session.presentLauncherBGRA(frame, 2, 2, 8)),
            "framework UI frame traverses runtime graphics and SurfaceSlot");

    const auto* graphics = session.launcherGraphicsSurface();
    require(graphics != nullptr && graphics->windowID() == window->windowID() &&
                graphics->api() == android::AndroidGraphicsAPI::PlatformUI &&
                graphics->selection().mosaicBackend == MOSAICGraphicsBackendNativeMetal &&
                graphics->selection().hardwareAccelerated &&
                graphics->selection().metalBacked,
            "launcher root UI resolves NativeMetal on the original WindowServer window");

    bool sawSurfaceMarker = false;
    for (const auto& chunk : transport->takeOutput(1024 * 1024)) {
        if (chunk.stream == process::ProcessStream::Stdout &&
            chunk.data.find("__MOSAIC_SURFACE__") != std::string::npos) {
            sawSurfaceMarker = true;
        }
    }
    require(sawSurfaceMarker,
            "runtime Metal UI terminates in the shared SurfaceSlot host marker");

    require(static_cast<bool>(session.presentLauncherBGRA(frame, 2, 2, 8)),
            "steady-state framework UI reuses the same Metal graphics target");
    require(session.launcherGraphicsSurface() == graphics &&
                transport->pendingOutputBytes() == 0,
            "steady-state frames reuse graphics object and avoid per-frame stdout traffic");

    require(static_cast<bool>(session.terminate()),
            "runtime graphics session terminates normally");
    require(session.launcherGraphicsSurface() == nullptr &&
                sharedWindowServer.snapshot().windows.empty(),
            "terminated runtime exposes neither stale graphics target nor stale window state");

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return 0;
}
