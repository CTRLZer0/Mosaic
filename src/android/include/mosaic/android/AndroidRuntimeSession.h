/*
 * Mosaic — Android runtime session orchestration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: joins APK/DEX/ELF preflight, interpreted lifecycle execution, the
 *         Mosaic-backed Android platform services and launcher Activity window
 *         lifecycle into one runtime session. Windowing, graphics transport,
 *         VFS and sandbox state remain owned by existing Mosaic subsystems.
 * Changelog:
 * - 2026-08-31: share backend ownership with retained Surface/NDK/EGL objects.
 * - 2026-08-31: attach provider-backed graphics targets to the launcher WindowID.
 * - 2026-08-31: expose SurfaceSlot-first launcher frame publication.
 * - 2026-08-31: execute app-defined launcher onCreate before start/resume.
 * - 2026-08-31: initial prepared-package and launcher-session contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <mosaic/android/AndroidActivityWindow.h>
#include <mosaic/android/AndroidElf.h>
#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/AndroidGraphicsSurface.h>
#include <mosaic/android/AndroidLaunch.h>
#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/android/DexFile.h>
#include <mosaic/android/DexMetadata.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidPreparedDex { std::string entryName; DexFileInfo info; };
struct AndroidPreparedNativeLibrary { std::string entryName; AndroidElfInfo info; };

struct AndroidPreparedPackage {
    AndroidLaunchDescriptor launch;
    std::vector<AndroidPreparedDex> dexFiles;
    std::vector<AndroidPreparedNativeLibrary> nativeLibraries;
    std::string launcherClassDescriptor;
    DexApkClassDefinition launcherClass;
    std::optional<DexApkMethodDefinition> launcherOnCreate;
};

core::Status prepareAndroidRuntimePackage(const std::filesystem::path& apkPath,
                                          AndroidPreparedPackage& out);

enum class AndroidRuntimeSessionState : uint8_t { Prepared, Foreground, Background, Terminated };

struct AndroidRuntimeSessionConfig {
    MosaicAndroidBackendConfig backend;
    std::string inputKey;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    windowserver::WindowFrame launcherFrame;
};

class AndroidRuntimeSession {
public:
    AndroidRuntimeSession() = default;
    AndroidRuntimeSession(const AndroidRuntimeSession&) = delete;
    AndroidRuntimeSession& operator=(const AndroidRuntimeSession&) = delete;
    AndroidRuntimeSession(AndroidRuntimeSession&&) noexcept = default;
    AndroidRuntimeSession& operator=(AndroidRuntimeSession&&) noexcept = default;

    static core::Status prepare(const std::filesystem::path& apkPath,
                                AndroidRuntimeSessionConfig config,
                                AndroidRuntimeSession& out);
    static core::Status create(AndroidPreparedPackage package,
                               AndroidRuntimeSessionConfig config,
                               AndroidRuntimeSession& out);

    core::Status launch();
    core::Status pause();
    core::Status resume();
    core::Status stop();
    core::Status resizeLauncher(windowserver::WindowFrame frame);
    core::Status presentLauncherSurface(uint32_t surfaceID,
                                        uint32_t surfaceWidth,
                                        uint32_t surfaceHeight);
    core::Status configureLauncherGraphics(AndroidGraphicsAPI api,
                                           uint32_t pixelWidth,
                                           uint32_t pixelHeight);
    core::Status presentLauncherBGRA(std::span<const uint8_t> pixels,
                                     uint32_t width,
                                     uint32_t height,
                                     uint32_t sourceStride);

    AndroidGraphicsSurface* launcherGraphicsSurface() noexcept {
        return state_ != AndroidRuntimeSessionState::Terminated ? launcherGraphics_.get() : nullptr;
    }
    const AndroidGraphicsSurface* launcherGraphicsSurface() const noexcept {
        return state_ != AndroidRuntimeSessionState::Terminated ? launcherGraphics_.get() : nullptr;
    }

    core::Status flushPresentation();
    core::Status terminate();

    AndroidRuntimeSessionState state() const noexcept { return state_; }
    const AndroidPreparedPackage& package() const noexcept { return package_; }
    const MosaicAndroidBackend* backend() const noexcept { return backend_.get(); }
    MosaicAndroidBackend* backend() noexcept { return backend_.get(); }
    const AndroidExecutionContext* execution() const noexcept { return execution_.get(); }
    AndroidExecutionContext* execution() noexcept { return execution_.get(); }
    AndroidObjectHandle launcherActivityHandle() const noexcept { return launcherActivityHandle_; }
    bool launcherOnCreateExecuted() const noexcept { return launcherOnCreateExecuted_; }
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
    core::Status ensureLauncherOnCreate();
    void synchronizeStateFromLauncher() noexcept;
    void releaseRuntimeObjects() noexcept;

    AndroidPreparedPackage package_;
    AndroidRuntimeSessionConfig config_;
    std::shared_ptr<MosaicAndroidBackend> backend_;
    std::shared_ptr<AndroidExecutionContext> execution_;
    AndroidActivityWindowSession launcher_;
    std::unique_ptr<AndroidGraphicsSurface> launcherGraphics_;
    AndroidObjectHandle launcherActivityHandle_ = 0;
    bool launcherOnCreateExecuted_ = false;
    bool launcherCreated_ = false;
    AndroidRuntimeSessionState state_ = AndroidRuntimeSessionState::Terminated;
};

}  // namespace mosaic::android
