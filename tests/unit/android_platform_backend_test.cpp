/*
 * Mosaic — Android platform backend contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies that Android runtime services terminate in Mosaic's existing
 *         VFS/sandbox/process/window-server/graphics/SurfaceSlot substrate.
 * Changelog:
 * - 2026-08-31: prove SurfaceSlot is the primary Android cross-runner frame transport.
 * - 2026-08-31: prove first Activity resolves NativeMetal through Mosaic graphics.
 * - 2026-08-31: require host WindowServer injection and generic window protocol.
 * - 2026-08-31: initial backend reuse and window routing contracts.
 */
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/core/GuestWindowProtocol.h>
#include <mosaic/core/SurfaceSlot.h>

#include "TestSupport.h"

namespace {

std::vector<uint8_t> readAll(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>());
}

MosaicSurfaceSlotHeader readHeader(const std::vector<uint8_t>& bytes) {
    MosaicSurfaceSlotHeader header{};
    require(bytes.size() >= sizeof(header), "SurfaceSlot file contains a complete header");
    std::memcpy(&header, bytes.data(), sizeof(header));
    return header;
}

std::span<const uint8_t> publishedPixels(const std::vector<uint8_t>& bytes,
                                         const MosaicSurfaceSlotHeader& header) {
    const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
        header.generation, header.height, header.stride, bytes.size());
    const size_t count = MosaicSurfaceSlotBufferBytes(header.height, header.stride);
    require(offset <= bytes.size() && count <= bytes.size() - offset,
            "SurfaceSlot published generation stays within mapped bytes");
    return std::span<const uint8_t>(bytes.data() + offset, count);
}

}  // namespace

int main() {
    using namespace mosaic;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-android-backend-test-" + std::to_string(getpid()));
    const auto packageRoot = root / "package";
    const auto systemRoot = root / "system";
    const auto surfaceRoot = root / "shared-surfaces";
    const auto sharedVfsRoot = root / "shared-vfs";
    std::filesystem::create_directories(packageRoot);
    std::filesystem::create_directories(systemRoot / "bin");
    std::filesystem::create_directories(sharedVfsRoot / "Files" / "Projects");
    std::filesystem::create_directories(sharedVfsRoot / "Shared");
    std::ofstream(packageRoot / "base.apk") << "apk";

    auto transport = std::make_shared<process::ProcessTransport>();
    windowserver::WindowServer sharedWindowServer;
    android::MosaicAndroidBackendConfig config;
    config.sharedVfsRoot = sharedVfsRoot.string();
    config.sharedStorageAccess = android::AndroidSharedStorageAccess::ReadWrite;
    config.packageName = "com.example.mosaic.android";
    config.packageRoot = packageRoot.string();
    config.transport = transport;
    config.windowServer = &sharedWindowServer;
    config.surfaceSlotRoot = surfaceRoot.string();
    config.systemMounts.push_back({"/system", systemRoot.string(), true});

    android::MosaicAndroidBackend backend;
    require(static_cast<bool>(android::MosaicAndroidBackend::create(std::move(config), backend)),
            "Android backend composes Mosaic core services");
    require(backend.windowServer() == &sharedWindowServer && !backend.ownsWindowServer(),
            "production-style Android backend reuses the host Mosaic WindowServer instance");
    require(backend.surfaceSlotRoot() == surfaceRoot.string(),
            "Android backend retains the host-provided shared SurfaceSlot root");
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
                "/storage/emulated/0/Projects/shared.txt",
                process::SandboxAccess::Write, resolved)) &&
                resolved == (sharedVfsRoot / "Files" / "Projects" / "shared.txt").string(),
            "Android shared storage is a namespace view over Mosaic /Files");
    require(static_cast<bool>(backend.resolvePath(
                "/sdcard/Projects/shared.txt",
                process::SandboxAccess::Read, resolved)) &&
                resolved == (sharedVfsRoot / "Files" / "Projects" / "shared.txt").string(),
            "legacy Android /sdcard aliases the same Mosaic shared bytes");
    require(static_cast<bool>(backend.resolvePath(
                "/data/app/" + package + "/base.apk",
                process::SandboxAccess::Read, resolved)) &&
                resolved == (packageRoot / "base.apk").string(),
            "Android /data/app package view resolves to the Mosaic Applications payload");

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

    const auto activity = backend.createWindow("MainActivity", {20, 30, 640, 480});
    require(activity != 0, "Android Activity creates a Mosaic WindowServer window");
    require(sharedWindowServer.window(activity).has_value(),
            "Android-created window is immediately visible in the injected host WindowServer");

#if defined(__APPLE__)
    const auto* platformGraphics = backend.platformGraphicsSelection();
    require(platformGraphics != nullptr && platformGraphics->hardwareAccelerated &&
                platformGraphics->metalBacked && platformGraphics->backendName == "metal",
            "first Android Activity resolves Mosaic NativeMetal hardware rendering");
    require(platformGraphics->presentationName.empty(),
            "cross-runner Android presentation is SurfaceSlot, not a second IOSurface policy");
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

    // Retain direct IOSurface metadata as a compatibility path, but prove that
    // it still derives all logical window state from the shared WindowServer.
    android::AndroidWindowSurface directSurface;
    directSurface.surfaceID = 77;
    directSurface.surfaceWidth = 1280;
    directSurface.surfaceHeight = 960;
    directSurface.inputKey = "slot0-gen1";
    directSurface.windowID = activity;
    directSurface.screenWidth = 1194;
    directSurface.screenHeight = 834;
    require(backend.publishWindowSurface(directSurface) == process::ProcessIOStatus::Accepted,
            "optional direct surface metadata uses Mosaic process transport");

    const auto directChunk = transport->takeOutputChunk(4096);
    core::GuestWindowSurfaceUpdate directPublished;
    require(directChunk.has_value() &&
                core::decodeGuestWindowSurfaceLine(directChunk->data, directPublished) &&
                directPublished.surfaceID == directSurface.surfaceID &&
                directPublished.windowID == activity &&
                directPublished.x == 20 && directPublished.y == 30 &&
                directPublished.width == 640 && directPublished.height == 480 &&
                directPublished.visible && directPublished.alive && directPublished.zOrder > 0,
            "direct surface record still derives state from Mosaic WindowServer");

    const std::array<uint8_t, 16> firstFrame = {
        1, 2, 3, 255, 4, 5, 6, 255,
        7, 8, 9, 255, 10, 11, 12, 255,
    };
    require(static_cast<bool>(backend.publishWindowBGRA(
                activity, firstFrame, 2, 2, 8, "slot0-gen1", 1194, 834)),
            "Android primary frame path publishes through Mosaic SurfaceSlot");

    const auto firstSlotOutput = transport->takeOutputChunk(8192);
    require(firstSlotOutput.has_value(),
            "first SurfaceSlot publication announces window metadata and slot path");
    const std::string& firstOutput = firstSlotOutput->data;
    const size_t firstNewline = firstOutput.find('\n');
    require(firstNewline != std::string::npos,
            "SurfaceSlot announcement follows a complete generic window record");
    core::GuestWindowSurfaceUpdate slotMetadata;
    require(core::decodeGuestWindowSurfaceLine(firstOutput.substr(0, firstNewline), slotMetadata) &&
                slotMetadata.windowID == activity && slotMetadata.surfaceID == 0 &&
                slotMetadata.surfaceWidth == 2 && slotMetadata.surfaceHeight == 2 &&
                slotMetadata.x == 20 && slotMetadata.y == 30 &&
                slotMetadata.width == 640 && slotMetadata.height == 480,
            "SurfaceSlot metadata remains WindowServer-authoritative");

    constexpr std::string_view surfaceMarker = "__MOSAIC_SURFACE__";
    const size_t marker = firstOutput.find(surfaceMarker, firstNewline + 1);
    require(marker != std::string::npos,
            "SurfaceSlot path uses Mosaic's existing runtime-neutral marker");
    const size_t pathStart = marker + surfaceMarker.size();
    const size_t pathEnd = firstOutput.find('\n', pathStart);
    const std::filesystem::path slotPath = firstOutput.substr(
        pathStart, pathEnd == std::string::npos ? std::string::npos : pathEnd - pathStart);
    require(slotPath.parent_path() == surfaceRoot && std::filesystem::is_regular_file(slotPath),
            "Android writes into the host-provided shared SurfaceSlot directory");

    auto firstSlot = readAll(slotPath);
    auto firstHeader = readHeader(firstSlot);
    require(MosaicSurfaceSlotHeaderIsValid(&firstHeader, firstSlot.size()) &&
                firstHeader.window_key == activity && firstHeader.width == 2 &&
                firstHeader.height == 2 && firstHeader.generation == 1,
            "Android SurfaceSlot uses the existing Mosaic header and first generation");
    require(std::equal(firstFrame.begin(), firstFrame.end(),
                       publishedPixels(firstSlot, firstHeader).begin()),
            "first Android SurfaceSlot generation contains the submitted BGRA frame");

    const std::array<uint8_t, 16> secondFrame = {
        21, 22, 23, 255, 24, 25, 26, 255,
        27, 28, 29, 255, 30, 31, 32, 255,
    };
    require(static_cast<bool>(backend.publishWindowBGRA(
                activity, secondFrame, 2, 2, 8, "slot0-gen1", 1194, 834)),
            "subsequent Android frames reuse the existing SurfaceSlot mapping");
    require(transport->pendingOutputBytes() == 0,
            "steady-state SurfaceSlot frames do not emit per-frame stdout traffic");

    auto secondSlot = readAll(slotPath);
    auto secondHeader = readHeader(secondSlot);
    require(secondHeader.generation == 2 &&
                std::equal(secondFrame.begin(), secondFrame.end(),
                           publishedPixels(secondSlot, secondHeader).begin()),
            "second Android frame advances generation and selects alternate buffer");

    android::AndroidWindowSurface forged = directSurface;
    forged.inputKey = "invalid,key";
    require(backend.publishWindowSurface(forged) == process::ProcessIOStatus::Invalid,
            "Android surface protocol rejects unsafe transport tokens");

    android::AndroidWindowSurface missing = directSurface;
    missing.windowID = activity + 1000;
    require(backend.publishWindowSurface(missing) == process::ProcessIOStatus::Invalid,
            "Android cannot publish a surface for a window absent from WindowServer");

    require(static_cast<bool>(backend.destroyWindow(activity)) &&
                sharedWindowServer.snapshot().windows.empty(),
            "Android Activity destruction removes authoritative shared Mosaic window state");
    require(!std::filesystem::exists(slotPath),
            "destroying an Android window retires its transient SurfaceSlot file");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "mosaic Android platform backend tests passed\n";
    return 0;
}
