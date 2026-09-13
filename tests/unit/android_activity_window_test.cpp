/*
 * Mosaic — Android Activity window lifecycle contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies Activity lifecycle, surface publication and backpressure all
 *         terminate in the existing Mosaic WindowServer/presentation path.
 */
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

#include <unistd.h>

#include <mosaic/android/AndroidActivityWindow.h>
#include <mosaic/core/GuestWindowProtocol.h>

#include "TestSupport.h"

namespace {

mosaic::android::MosaicAndroidBackend makeBackend(
    const std::filesystem::path& root,
    const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    namespace fs = std::filesystem;
    fs::create_directories(root / "package");

    mosaic::android::MosaicAndroidBackendConfig config;
    config.storageRoot = (root / "containers").string();
    config.packageName = "com.example.activity";
    config.packageRoot = (root / "package").string();
    config.transport = transport;

    mosaic::android::MosaicAndroidBackend backend;
    require(static_cast<bool>(
                mosaic::android::MosaicAndroidBackend::create(std::move(config), backend)),
            "Activity test backend initializes");
    return backend;
}

mosaic::core::GuestWindowSurfaceUpdate takeWindowUpdate(
    const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    const auto chunk = transport->takeOutputChunk(4096);
    require(chunk.has_value() && chunk->stream == mosaic::process::ProcessStream::Stdout,
            "Activity lifecycle publishes one stdout window record");
    mosaic::core::GuestWindowSurfaceUpdate update;
    require(mosaic::core::decodeGuestWindowSurfaceLine(chunk->data, update),
            "Activity lifecycle record uses generic guest-window protocol");
    return update;
}

}  // namespace

int main() {
    using namespace mosaic;
    namespace fs = std::filesystem;

    const auto root = fs::temp_directory_path() /
        ("mosaic-android-activity-window-test-" + std::to_string(getpid()));
    auto transport = std::make_shared<process::ProcessTransport>();
    auto backend = makeBackend(root / "normal", transport);

    android::AndroidActivityWindowConfig config;
    config.title = "MainActivity";
    config.inputKey = "slot0-gen3";
    config.initialFrame = {20, 30, 640, 480};
    config.screenWidth = 1194;
    config.screenHeight = 834;

    android::AndroidActivityWindowSession activity;
    require(static_cast<bool>(android::AndroidActivityWindowSession::create(
                backend, config, activity)) &&
                activity.state() == android::AndroidActivityWindowState::Created &&
                activity.windowID() != 0,
            "Activity creation allocates exactly one Mosaic window identity");

    const auto created = backend.windowSnapshot();
    require(created.windows.size() == 1 && !created.windows.front().visible,
            "new Activity window begins hidden in authoritative WindowServer state");

    require(static_cast<bool>(activity.start()) &&
                activity.state() == android::AndroidActivityWindowState::Started,
            "Activity start transitions through WindowServer");
    auto update = takeWindowUpdate(transport);
    require(update.windowID == activity.windowID() && update.surfaceID == 0 &&
                update.visible && update.alive &&
                update.x == 20 && update.y == 30 &&
                update.width == 640 && update.height == 480,
            "Activity start publishes metadata from WindowServer without a fake surface");

    require(static_cast<bool>(activity.resume()) &&
                activity.state() == android::AndroidActivityWindowState::Resumed &&
                backend.windowSnapshot().focusedWindow.value_or(0) == activity.windowID(),
            "Activity resume delegates focus and z-order to WindowServer");
    update = takeWindowUpdate(transport);
    const int64_t resumedZ = update.zOrder;
    require(update.visible && resumedZ > 0,
            "resume publication reflects WindowServer visibility and stacking");

    require(static_cast<bool>(activity.presentSurface(77, 1280, 960)),
            "Activity backing surface enters shared guest-window transport");
    update = takeWindowUpdate(transport);
    require(update.surfaceID == 77 && update.surfaceWidth == 1280 &&
                update.surfaceHeight == 960 && update.zOrder == resumedZ &&
                update.windowID == activity.windowID(),
            "surface publication reuses the exact current WindowServer descriptor");

    require(static_cast<bool>(activity.resize({100, 120, 800, 600})),
            "Activity configuration change mutates existing Mosaic window");
    update = takeWindowUpdate(transport);
    require(update.surfaceID == 0 && update.x == 100 && update.y == 120 &&
                update.width == 800 && update.height == 600,
            "resize is a metadata-only compositor update, not a replacement window");
    require(backend.windowSnapshot().windows.size() == 1,
            "Activity resize preserves window identity");

    require(static_cast<bool>(activity.pause()) &&
                activity.state() == android::AndroidActivityWindowState::Paused,
            "Activity pause updates lifecycle through WindowServer");
    update = takeWindowUpdate(transport);
    require(update.visible,
            "paused Activity remains presentable until stop semantics hide it");

    require(static_cast<bool>(activity.stop()) &&
                activity.state() == android::AndroidActivityWindowState::Stopped,
            "Activity stop hides the existing Mosaic window");
    update = takeWindowUpdate(transport);
    require(!update.visible && update.alive,
            "stopped Activity publishes hidden metadata without destroying its identity");

    require(static_cast<bool>(activity.start()),
            "stopped Activity can restart using the same WindowServer identity");
    (void)takeWindowUpdate(transport);
    require(static_cast<bool>(activity.resume()),
            "restarted Activity can resume using the same WindowServer identity");
    (void)takeWindowUpdate(transport);

    const mosaic::android::AndroidWindowID retiringID = activity.windowID();
    require(static_cast<bool>(activity.destroy()) &&
                activity.state() == android::AndroidActivityWindowState::Destroyed &&
                activity.windowID() == 0 && backend.windowSnapshot().windows.empty(),
            "Activity destroy removes logical WindowServer state only after presentation tombstone");
    update = takeWindowUpdate(transport);
    require(update.windowID == retiringID && !update.alive && update.surfaceID == 0,
            "Activity destroy emits compositor tombstone before forgetting window identity");
    require(static_cast<bool>(activity.destroy()),
            "Activity destroy is idempotent after successful retirement");

    // Backpressure must never fork lifecycle truth between Android and Mosaic.
    process::ProcessTransportLimits limits;
    limits.maxOutputBytes = 256;
    auto pressuredTransport = std::make_shared<process::ProcessTransport>(limits);
    auto pressuredBackend = makeBackend(root / "backpressure", pressuredTransport);
    android::AndroidActivityWindowConfig pressuredConfig = config;
    pressuredConfig.title = "BackpressuredActivity";

    android::AndroidActivityWindowSession pressured;
    require(static_cast<bool>(android::AndroidActivityWindowSession::create(
                pressuredBackend, pressuredConfig, pressured)),
            "backpressure Activity creates normally");

    const std::string filler(220, 'x');
    require(pressuredTransport->writeOutput(process::ProcessStream::Stdout, filler) ==
                process::ProcessIOStatus::Accepted,
            "test fills output queue below its hard limit");

    const auto startStatus = pressured.start();
    require(!static_cast<bool>(startStatus) && pressured.presentationDirty() &&
                pressured.state() == android::AndroidActivityWindowState::Started &&
                pressuredBackend.windowSnapshot().windows.front().visible,
            "transport backpressure does not roll back authoritative Activity/WindowServer state");

    const auto fillerChunk = pressuredTransport->takeOutputChunk(4096);
    require(fillerChunk.has_value() && fillerChunk->data == filler,
            "backpressure test drains the blocking output");
    require(static_cast<bool>(pressured.flushPresentation()) &&
                !pressured.presentationDirty(),
            "dirty Activity presentation retries from current WindowServer state");
    update = takeWindowUpdate(pressuredTransport);
    require(update.windowID == pressured.windowID() && update.visible,
            "retried presentation publishes the current authoritative snapshot");

    require(static_cast<bool>(pressured.destroy()),
            "backpressured Activity can retire cleanly after presentation catches up");
    (void)takeWindowUpdate(pressuredTransport);

    std::error_code error;
    fs::remove_all(root, error);
    std::cout << "mosaic Android Activity window tests passed\n";
    return 0;
}
