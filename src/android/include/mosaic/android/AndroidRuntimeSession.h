/*
 * Mosaic — Android runtime session orchestration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: joins APK/DEX/ELF preflight, the Mosaic-backed Android platform
 *         services and launcher Activity lifecycle into one runtime session.
 *         Windowing, transport, VFS and sandbox state remain owned by the
 *         existing Mosaic subsystems.
 * Changelog:
 * - 2026-08-31: retain launcher class ownership and resolved app-side onCreate override.
 * - 2026-08-31: initial prepared-package and launcher-session contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/android/AndroidActivityWindow.h>
#include <mosaic/android/AndroidElf.h>
#include <mosaic/android/AndroidLaunch.h>
#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/android/DexFile.h>
#include <mosaic/android/DexMetadata.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidPreparedDex {
    std::string entryName;
    DexFileInfo info;
};

struct AndroidPreparedNativeLibrary {
    std::string entryName;
    AndroidElfInfo info;
};

/// Immutable preflight result that can be cached by a future Android package
/// store. No runtime/window resources are allocated while building it.
struct AndroidPreparedPackage {
    AndroidLaunchDescriptor launch;
    std::vector<AndroidPreparedDex> dexFiles;
    std::vector<AndroidPreparedNativeLibrary> nativeLibraries;

    std::string launcherClassDescriptor;
    DexApkClassDefinition launcherClass;

    /// First app-defined override of Activity.onCreate(Bundle) encountered
    /// while walking launcher -> app superclass chain. Empty means lifecycle
    /// dispatch reaches the framework boundary without an application override.
    std::optional<DexApkMethodDefinition> launcherOnCreate;
};

/// Fully validates the portions of an APK consumed by the current runtime:
/// compiled manifest/launch metadata, every DEX image, every selected
/// arm64-v8a ELF shared object, and launcher class/lifecycle ownership.
core::Status prepareAndroidRuntimePackage(const std::filesystem::path& apkPath,
                                          AndroidPreparedPackage& out);

enum class AndroidRuntimeSessionState : uint8_t {
    Prepared,
    Foreground,
    Background,
    Terminated,
};

struct AndroidRuntimeSessionConfig {
    MosaicAndroidBackendConfig backend;
    std::string inputKey;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    windowserver::WindowFrame launcherFrame;
};

/// One Android package invocation. The session owns a stable-address platform
/// backend and at most one launcher Activity window; Activity geometry/focus
/// remain authoritative in Mosaic WindowServer.
class AndroidRuntimeSession {
public:
    AndroidRuntimeSession() = default;
    AndroidRuntimeSession(const AndroidRuntimeSession&) = delete;
    AndroidRuntimeSession& operator=(const AndroidRuntimeSession&) = delete;
    AndroidRuntimeSession(AndroidRuntimeSession&&) noexcept = default;
    AndroidRuntimeSession& operator=(AndroidRuntimeSession&&) noexcept = default;

    /// Convenience path used by the eventual APK RuntimeProvider.
    static core::Status prepare(const std::filesystem::path& apkPath,
                                AndroidRuntimeSessionConfig config,
                                AndroidRuntimeSession& out);

    /// Creates a runtime from an already validated/cached package preflight.
    static core::Status create(AndroidPreparedPackage package,
                               AndroidRuntimeSessionConfig config,
                               AndroidRuntimeSession& out);

    /// Creates/starts/resumes the MAIN/LAUNCHER Activity. The operation is
    /// retryable after presentation backpressure and never allocates a second
    /// WindowServer identity for the same launcher.
    core::Status launch();
    core::Status pause();
    core::Status resume();
    core::Status stop();
    core::Status resizeLauncher(windowserver::WindowFrame frame);
    core::Status presentLauncherSurface(uint32_t surfaceID,
                                        uint32_t surfaceWidth,
                                        uint32_t surfaceHeight);
    core::Status flushPresentation();

    /// Drives the launcher through pause/stop/destroy. Each step is retryable;
    /// a backpressured tombstone keeps the logical window allocated until the
    /// host compositor has observed retirement.
    core::Status terminate();

    AndroidRuntimeSessionState state() const noexcept { return state_; }
    const AndroidPreparedPackage& package() const noexcept { return package_; }
    const MosaicAndroidBackend* backend() const noexcept { return backend_.get(); }
    MosaicAndroidBackend* backend() noexcept { return backend_.get(); }
    const AndroidActivityWindowSession* launcherWindow() const noexcept {
        return launcherCreated_ ? &launcher_ : nullptr;
    }
    AndroidActivityWindowSession* launcherWindow() noexcept {
        return launcherCreated_ ? &launcher_ : nullptr;
    }
    bool presentationDirty() const noexcept {
        return launcherCreated_ && launcher_.presentationDirty();
    }

private:
    core::Status ensureLauncherWindow();
    void synchronizeStateFromLauncher() noexcept;

    AndroidPreparedPackage package_;
    AndroidRuntimeSessionConfig config_;
    std::unique_ptr<MosaicAndroidBackend> backend_;
    AndroidActivityWindowSession launcher_;
    bool launcherCreated_ = false;
    AndroidRuntimeSessionState state_ = AndroidRuntimeSessionState::Terminated;
};

}  // namespace mosaic::android
