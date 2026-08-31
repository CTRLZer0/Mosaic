/*
 * Mosaic — Android runtime session orchestration implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates APK runtime payloads and drives interpreted launcher
 *         lifecycle over Mosaic's existing backend and WindowServer stack.
 * Changelog:
 * - 2026-08-31: retain the platform backend across native-window/EGL handles.
 * - 2026-08-31: bind launcher Activity objects to the authoritative WindowServer identity before onCreate.
 * - 2026-08-31: execute app-defined launcher onCreate before start/resume.
 * - 2026-08-31: resolve launcher class ownership and app-side onCreate inheritance during preflight.
 * - 2026-08-31: initial APK preflight and retryable launcher lifecycle.
 */
#include <mosaic/android/AndroidRuntimeSession.h>

#include <mosaic/android/AndroidBackendOwnership.h>
#include <mosaic/core/GuestWindowProtocol.h>

#include <cmath>
#include <unordered_set>
#include <utility>

namespace mosaic::android {
namespace {

constexpr size_t kMaximumLauncherHierarchyDepth = 256;
constexpr std::string_view kActivityOnCreatePrototype = "(Landroid/os/Bundle;)V";

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool validFrame(const windowserver::WindowFrame& frame) noexcept {
    return std::isfinite(frame.x) && std::isfinite(frame.y) &&
           std::isfinite(frame.width) && std::isfinite(frame.height) &&
           frame.width > 0.0 && frame.height > 0.0 &&
           frame.width <= static_cast<double>(core::kGuestWindowMaximumExtent) &&
           frame.height <= static_cast<double>(core::kGuestWindowMaximumExtent);
}

template <typename PreparedEntry>
bool sameEntryOrder(const std::vector<std::string>& expected,
                    const std::vector<PreparedEntry>& prepared) {
    if (expected.size() != prepared.size()) return false;
    for (size_t index = 0; index < expected.size(); ++index) {
        if (expected[index] != prepared[index].entryName) return false;
    }
    return true;
}

bool dexEntryExists(const AndroidPreparedPackage& package, std::string_view entry) {
    for (const auto& dex : package.dexFiles) {
        if (dex.entryName == entry) return true;
    }
    return false;
}

core::Status resolveLauncherLifecycle(const std::filesystem::path& apkPath,
                                      AndroidPreparedPackage& prepared) {
    auto status = makeDexTypeDescriptor(prepared.launch.targetActivity,
                                        prepared.launcherClassDescriptor);
    if (!status) return status;

    status = findDexClassDefinitionFromApk(apkPath, prepared.launch.dexEntries,
                                           prepared.launcherClassDescriptor,
                                           prepared.launcherClass);
    if (!status) {
        if (status.code == core::StatusCode::NotFound) {
            return core::Status::error(core::StatusCode::Unsupported,
                "Android launcher class is not defined in the base APK DEX set");
        }
        return status;
    }

    std::unordered_set<std::string> visited;
    DexApkClassDefinition current = prepared.launcherClass;
    for (size_t depth = 0; depth < kMaximumLauncherHierarchyDepth; ++depth) {
        if (!visited.insert(current.definition.descriptor).second) {
            return invalid("Android launcher class hierarchy contains a cycle");
        }

        DexApkMethodDefinition method;
        status = findDexDefinedMethodFromApk(apkPath, prepared.launch.dexEntries,
                                             current.definition.descriptor,
                                             "onCreate", kActivityOnCreatePrototype,
                                             method);
        if (status) {
            prepared.launcherOnCreate = std::move(method);
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::NotFound) return status;

        const std::string& superclass = current.definition.superclassDescriptor;
        if (superclass.empty()) return core::Status::ok();

        DexApkClassDefinition parent;
        status = findDexClassDefinitionFromApk(apkPath, prepared.launch.dexEntries,
                                               superclass, parent);
        if (!status) {
            if (status.code == core::StatusCode::NotFound) return core::Status::ok();
            return status;
        }
        current = std::move(parent);
    }

    return core::Status::error(core::StatusCode::Unsupported,
                               "Android launcher class hierarchy exceeds runtime depth limit");
}

}  // namespace

core::Status prepareAndroidRuntimePackage(const std::filesystem::path& apkPath,
                                          AndroidPreparedPackage& out) {
    out = {};

    AndroidPreparedPackage prepared;
    auto status = buildAndroidLaunchDescriptor(apkPath, prepared.launch);
    if (!status) return status;

    prepared.dexFiles.reserve(prepared.launch.dexEntries.size());
    for (const auto& entry : prepared.launch.dexEntries) {
        AndroidPreparedDex dex;
        dex.entryName = entry;
        status = inspectDexFromApk(apkPath, entry, dex.info);
        if (!status) {
            return core::Status::error(status.code,
                std::string("Android DEX preflight failed for ") + entry + ": " + status.message);
        }
        prepared.dexFiles.push_back(std::move(dex));
    }

    prepared.nativeLibraries.reserve(prepared.launch.nativeLibraryEntries.size());
    for (const auto& entry : prepared.launch.nativeLibraryEntries) {
        AndroidPreparedNativeLibrary library;
        library.entryName = entry;
        status = inspectAndroidElfFromApk(apkPath, entry, library.info);
        if (!status) {
            return core::Status::error(status.code,
                std::string("Android native preflight failed for ") + entry + ": " + status.message);
        }
        prepared.nativeLibraries.push_back(std::move(library));
    }

    status = resolveLauncherLifecycle(apkPath, prepared);
    if (!status) return status;

    out = std::move(prepared);
    return core::Status::ok();
}

core::Status AndroidRuntimeSession::prepare(const std::filesystem::path& apkPath,
                                            AndroidRuntimeSessionConfig config,
                                            AndroidRuntimeSession& out) {
    AndroidPreparedPackage package;
    auto status = prepareAndroidRuntimePackage(apkPath, package);
    if (!status) return status;
    return create(std::move(package), std::move(config), out);
}

core::Status AndroidRuntimeSession::create(AndroidPreparedPackage package,
                                           AndroidRuntimeSessionConfig config,
                                           AndroidRuntimeSession& out) {
    if (package.launch.packageName.empty() || package.launch.targetActivity.empty()) {
        return invalid("Android prepared package has no launcher identity");
    }
    if (package.launch.dexEntries.empty() || package.dexFiles.empty()) {
        return invalid("Android prepared package has no validated DEX payload");
    }
    if (!sameEntryOrder(package.launch.dexEntries, package.dexFiles)) {
        return invalid("Android prepared DEX set does not match launch descriptor");
    }
    for (const auto& dex : package.dexFiles) {
        if (!dex.info.checksumVerified || dex.info.version.empty()) {
            return invalid("Android prepared package contains an unverified DEX image");
        }
    }

    std::string expectedLauncherDescriptor;
    auto status = makeDexTypeDescriptor(package.launch.targetActivity,
                                        expectedLauncherDescriptor);
    if (!status) return status;
    if (package.launcherClassDescriptor != expectedLauncherDescriptor ||
        package.launcherClass.definition.descriptor != expectedLauncherDescriptor ||
        package.launcherClass.dexEntryName.empty() ||
        !dexEntryExists(package, package.launcherClass.dexEntryName)) {
        return invalid("Android prepared launcher class metadata is inconsistent");
    }
    if (package.launcherOnCreate.has_value()) {
        const auto& entry = *package.launcherOnCreate;
        if (entry.dexEntryName.empty() || !dexEntryExists(package, entry.dexEntryName) ||
            entry.method.name != "onCreate" ||
            entry.method.prototypeDescriptor != kActivityOnCreatePrototype ||
            entry.method.classDescriptor.empty()) {
            return invalid("Android prepared launcher onCreate metadata is inconsistent");
        }
    }

    if (package.launch.hasNativeCode) {
        if (package.launch.nativeAbi != ApkAbi::Arm64V8a ||
            package.launch.nativeLibraryEntries.empty() ||
            !sameEntryOrder(package.launch.nativeLibraryEntries, package.nativeLibraries)) {
            return invalid("Android prepared native library set is incomplete");
        }
        for (const auto& library : package.nativeLibraries) {
            if (!library.info.positionIndependent || library.info.requestsTextRelocations) {
                return core::Status::error(core::StatusCode::Unsupported,
                    "Android prepared native library violates the arm64 runtime contract");
            }
        }
    } else if (!package.nativeLibraries.empty() ||
               !package.launch.nativeLibraryEntries.empty()) {
        return invalid("Android prepared package has native metadata without native code");
    }

    if (!core::isGuestWindowProtocolToken(config.inputKey)) {
        return invalid("Android runtime input key is not transport-safe");
    }
    if (config.screenWidth == 0 || config.screenHeight == 0 ||
        config.screenWidth > core::kGuestWindowMaximumExtent ||
        config.screenHeight > core::kGuestWindowMaximumExtent) {
        return invalid("Android runtime logical screen size is invalid");
    }

    if (config.launcherFrame.width == 0.0 && config.launcherFrame.height == 0.0) {
        config.launcherFrame = {0.0, 0.0,
            static_cast<double>(config.screenWidth),
            static_cast<double>(config.screenHeight)};
    }
    if (!validFrame(config.launcherFrame)) {
        return invalid("Android launcher window frame is invalid");
    }

    if (config.backend.packageName.empty()) {
        config.backend.packageName = package.launch.packageName;
    } else if (config.backend.packageName != package.launch.packageName) {
        return invalid("Android backend package name does not match APK manifest");
    }

    auto backend = std::make_shared<MosaicAndroidBackend>();
    status = MosaicAndroidBackend::create(config.backend, *backend);
    if (!status) return status;

    std::shared_ptr<AndroidExecutionContext> execution;
    if (package.launcherOnCreate.has_value()) {
        AndroidExecutionConfig executionConfig;
        executionConfig.apkPath = package.launch.apkPath;
        executionConfig.dexEntries = package.launch.dexEntries;
        status = AndroidExecutionContext::create(std::move(executionConfig),
                                                 backend.get(), execution);
        if (!status) return status;
    }

    registerAndroidBackendOwner(backend);

    AndroidRuntimeSession candidate;
    candidate.package_ = std::move(package);
    candidate.config_ = std::move(config);
    candidate.backend_ = std::move(backend);
    candidate.execution_ = std::move(execution);
    candidate.state_ = AndroidRuntimeSessionState::Prepared;
    out = std::move(candidate);
    return core::Status::ok();
}

core::Status AndroidRuntimeSession::ensureLauncherWindow() {
    if (state_ == AndroidRuntimeSessionState::Terminated || backend_ == nullptr) {
        return invalid("Android runtime session is terminated");
    }
    if (launcherCreated_) return core::Status::ok();

    AndroidActivityWindowConfig window;
    window.title = package_.launch.targetActivity;
    window.inputKey = config_.inputKey;
    window.initialFrame = config_.launcherFrame;
    window.screenWidth = config_.screenWidth;
    window.screenHeight = config_.screenHeight;

    auto status = AndroidActivityWindowSession::create(*backend_, std::move(window), launcher_);
    if (!status) return status;
    launcherCreated_ = true;
    synchronizeStateFromLauncher();
    return core::Status::ok();
}

core::Status AndroidRuntimeSession::ensureLauncherOnCreate() {
    if (launcherOnCreateExecuted_) return core::Status::ok();
    if (!launcherCreated_) return invalid("Android launcher window is not attached for onCreate");

    if (!package_.launcherOnCreate.has_value()) {
        launcherOnCreateExecuted_ = true;
        return core::Status::ok();
    }
    if (!execution_) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android launcher execution context is missing");
    }

    if (launcherActivityHandle_ == 0) {
        auto status = execution_->allocateObject(package_.launcherClassDescriptor,
                                                 launcherActivityHandle_);
        if (!status) return status;
    }

    AndroidActivityWindowBinding binding;
    binding.windowID = launcher_.windowID();
    binding.width = config_.screenWidth;
    binding.height = config_.screenHeight;
    binding.screenWidth = config_.screenWidth;
    binding.screenHeight = config_.screenHeight;
    binding.inputKey = config_.inputKey;
    auto status = execution_->bindActivityWindow(launcherActivityHandle_, std::move(binding));
    if (!status) return status;

    status = execution_->executeActivityOnCreate(
        package_.launcherClassDescriptor, *package_.launcherOnCreate,
        launcherActivityHandle_, 0);
    if (!status) return status;

    launcherOnCreateExecuted_ = true;
    return core::Status::ok();
}

void AndroidRuntimeSession::synchronizeStateFromLauncher() noexcept {
    if (!launcherCreated_) {
        if (state_ != AndroidRuntimeSessionState::Terminated)
            state_ = AndroidRuntimeSessionState::Prepared;
        return;
    }

    switch (launcher_.state()) {
        case AndroidActivityWindowState::Resumed:
            state_ = AndroidRuntimeSessionState::Foreground;
            break;
        case AndroidActivityWindowState::Destroyed:
            state_ = AndroidRuntimeSessionState::Terminated;
            break;
        case AndroidActivityWindowState::Created:
        case AndroidActivityWindowState::Started:
        case AndroidActivityWindowState::Paused:
        case AndroidActivityWindowState::Stopped:
            state_ = AndroidRuntimeSessionState::Background;
            break;
    }
}

core::Status AndroidRuntimeSession::launch() {
    auto status = ensureLauncherWindow();
    if (!status) return status;
    if (launcher_.retirementPending()) {
        return invalid("Android launcher is already retiring");
    }

    status = ensureLauncherOnCreate();
    if (!status) {
        synchronizeStateFromLauncher();
        return status;
    }

    if (launcher_.presentationDirty()) {
        status = launcher_.flushPresentation();
        synchronizeStateFromLauncher();
        if (!status) return status;
    }

    if (launcher_.state() == AndroidActivityWindowState::Created ||
        launcher_.state() == AndroidActivityWindowState::Stopped) {
        status = launcher_.start();
        synchronizeStateFromLauncher();
        if (!status) return status;
    }

    if (launcher_.state() == AndroidActivityWindowState::Started ||
        launcher_.state() == AndroidActivityWindowState::Paused) {
        status = launcher_.resume();
        synchronizeStateFromLauncher();
        return status;
    }

    synchronizeStateFromLauncher();
    return launcher_.state() == AndroidActivityWindowState::Resumed
        ? core::Status::ok()
        : invalid("Android launcher could not enter resumed state");
}

core::Status AndroidRuntimeSession::pause() {
    if (!launcherCreated_ || launcher_.state() != AndroidActivityWindowState::Resumed) {
        return invalid("Android runtime pause requires a resumed launcher");
    }
    auto status = launcher_.pause();
    synchronizeStateFromLauncher();
    return status;
}

core::Status AndroidRuntimeSession::resume() {
    if (!launcherCreated_) return launch();
    if (launcher_.state() == AndroidActivityWindowState::Resumed) {
        synchronizeStateFromLauncher();
        return core::Status::ok();
    }
    if (launcher_.state() == AndroidActivityWindowState::Stopped) return launch();
    if (launcher_.state() != AndroidActivityWindowState::Started &&
        launcher_.state() != AndroidActivityWindowState::Paused) {
        return invalid("Android runtime resume is invalid for launcher state");
    }
    auto status = launcher_.resume();
    synchronizeStateFromLauncher();
    return status;
}

core::Status AndroidRuntimeSession::stop() {
    if (!launcherCreated_) return core::Status::ok();
    if (launcher_.retirementPending()) {
        return invalid("Android launcher is retiring and cannot be stopped again");
    }

    if (launcher_.state() == AndroidActivityWindowState::Resumed) {
        auto status = launcher_.pause();
        synchronizeStateFromLauncher();
        if (!status) return status;
    }

    if (launcher_.state() == AndroidActivityWindowState::Started ||
        launcher_.state() == AndroidActivityWindowState::Paused) {
        auto status = launcher_.stop();
        synchronizeStateFromLauncher();
        return status;
    }

    synchronizeStateFromLauncher();
    return launcher_.state() == AndroidActivityWindowState::Stopped ||
           launcher_.state() == AndroidActivityWindowState::Created
        ? core::Status::ok()
        : invalid("Android runtime stop is invalid for launcher state");
}

core::Status AndroidRuntimeSession::resizeLauncher(windowserver::WindowFrame frame) {
    if (!launcherCreated_) return invalid("Android launcher window has not been created");
    if (!validFrame(frame)) return invalid("Android launcher resize frame is invalid");
    return launcher_.resize(frame);
}

core::Status AndroidRuntimeSession::presentLauncherSurface(uint32_t surfaceID,
                                                           uint32_t surfaceWidth,
                                                           uint32_t surfaceHeight) {
    if (!launcherCreated_) return invalid("Android launcher window has not been created");
    return launcher_.presentSurface(surfaceID, surfaceWidth, surfaceHeight);
}

core::Status AndroidRuntimeSession::flushPresentation() {
    if (!launcherCreated_ || !launcher_.presentationDirty()) return core::Status::ok();
    auto status = launcher_.flushPresentation();
    synchronizeStateFromLauncher();
    return status;
}

void AndroidRuntimeSession::releaseRuntimeObjects() noexcept {
    launcherGraphics_.reset();
    execution_.reset();
    launcherActivityHandle_ = 0;
    launcherOnCreateExecuted_ = false;
    if (backend_ != nullptr) unregisterAndroidBackendOwner(backend_.get());
    backend_.reset();
}

core::Status AndroidRuntimeSession::terminate() {
    if (state_ == AndroidRuntimeSessionState::Terminated) {
        releaseRuntimeObjects();
        return core::Status::ok();
    }
    if (!launcherCreated_) {
        releaseRuntimeObjects();
        state_ = AndroidRuntimeSessionState::Terminated;
        return core::Status::ok();
    }

    if (launcher_.retirementPending()) {
        auto status = launcher_.destroy();
        synchronizeStateFromLauncher();
        if (!status) return status;
        launcherCreated_ = false;
        releaseRuntimeObjects();
        state_ = AndroidRuntimeSessionState::Terminated;
        return core::Status::ok();
    }

    auto status = stop();
    if (!status) return status;

    status = launcher_.destroy();
    synchronizeStateFromLauncher();
    if (!status) return status;

    launcherCreated_ = false;
    releaseRuntimeObjects();
    state_ = AndroidRuntimeSessionState::Terminated;
    return core::Status::ok();
}

}  // namespace mosaic::android
