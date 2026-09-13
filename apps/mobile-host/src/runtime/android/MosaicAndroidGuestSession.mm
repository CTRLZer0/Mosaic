/*
 * Mosaic — Android mobile guest session host.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicAndroidGuestSession.h"

#import <UIKit/UIKit.h>

#import "MosaicLibrary.h"
#import "MosaicLocalization.h"
#import "../../../../../src/platform/ios/MosaicSharedVFSStorage.h"

#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/runtime/ApplicationSessionManager.h>
#include <mosaic/windowserver/WorkspaceManager.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {
using mosaic::core::Status;
using mosaic::runtime::ApplicationSessionID;

struct LiveAndroidSession {
    ApplicationSessionID id = 0;
    std::string appKey;
    std::string inputKey;
    std::shared_ptr<mosaic::process::ProcessTransport> transport;
    mosaic::android::AndroidPreparedPackage prepared;
    mosaic::android::AndroidRuntimeSessionConfig config;
    std::unique_ptr<mosaic::android::AndroidRuntimeSession> runtime;
    std::mutex runtimeMutex;
    void (^outputHandler)(NSString*) = nil;
    MOSAICGuestTerminationHandler terminationHandler = nil;
    dispatch_source_t outputPump = nil;
};

class AndroidMobileSessionHost;

class AndroidLifecycleBackend final : public mosaic::runtime::ApplicationSessionBackend {
public:
    explicit AndroidLifecycleBackend(AndroidMobileSessionHost* host) : host_(host) {}
    Status suspend(const mosaic::runtime::ApplicationSessionSnapshot& session) override;
    Status resume(const mosaic::runtime::ApplicationSessionSnapshot& session) override;
    Status hibernate(const mosaic::runtime::ApplicationSessionSnapshot& session) override;
    Status terminate(const mosaic::runtime::ApplicationSessionSnapshot& session,
                     mosaic::runtime::SessionTerminationMode mode) override;
private:
    AndroidMobileSessionHost* host_ = nullptr;
};

class AndroidMobileSessionHost {
public:
    AndroidMobileSessionHost() : workspace_(windowServer_) {
        lifecycleBackend_ = std::make_shared<AndroidLifecycleBackend>(this);
        sessions_ = std::make_unique<mosaic::runtime::ApplicationSessionManager>(workspace_, lifecycleBackend_);
    }

    static AndroidMobileSessionHost& shared() {
        static AndroidMobileSessionHost host;
        return host;
    }

    MOSAICGuestLaunchResult* launch(NSString* packageRoot,
                                    void (^outputHandler)(NSString*),
                                    MOSAICGuestTerminationHandler terminationHandler);
    bool ownsInputKey(NSString* inputKey) const;
    bool requestTermination(NSString* inputKey, NSString* reason);

    Status suspend(ApplicationSessionID id);
    Status resume(ApplicationSessionID id);
    Status hibernate(ApplicationSessionID id);
    Status terminateRuntime(ApplicationSessionID id);

private:
    std::shared_ptr<LiveAndroidSession> liveSession(ApplicationSessionID id) const;
    void drainOutput(const std::shared_ptr<LiveAndroidSession>& session) const;
    void startOutputPump(const std::shared_ptr<LiveAndroidSession>& session);
    void stopOutputPump(const std::shared_ptr<LiveAndroidSession>& session) const;
    Status ensureRuntime(const std::shared_ptr<LiveAndroidSession>& session) const;
    void forgetSession(const std::shared_ptr<LiveAndroidSession>& session);

    mutable std::mutex mutex_;
    mosaic::windowserver::WindowServer windowServer_;
    mosaic::windowserver::WorkspaceManager workspace_;
    std::shared_ptr<AndroidLifecycleBackend> lifecycleBackend_;
    std::unique_ptr<mosaic::runtime::ApplicationSessionManager> sessions_;
    std::unordered_map<ApplicationSessionID, std::shared_ptr<LiveAndroidSession>> byID_;
    std::unordered_map<std::string, ApplicationSessionID> byInputKey_;
};

static NSString* NSStringFromStatus(const Status& status) {
    if (status.message.empty()) return MOSAICL(@"runtime.launch.guest_launch_failed");
    return [NSString stringWithUTF8String:status.message.c_str()] ?: MOSAICL(@"runtime.launch.guest_launch_failed");
}

static MOSAICGuestLaunchResult* LaunchResult(BOOL ran, NSString* title, NSString* message,
                                             NSString* inputKey, BOOL running) {
    MOSAICGuestLaunchResult* result = [MOSAICGuestLaunchResult new];
    result.ran = ran;
    result.title = title ?: MOSAICL(@"runtime.launch.guest_launch_failed");
    result.message = message ?: @"";
    result.duration = 0;
    result.exitCode = ran ? 0 : 1;
    result.inputKey = inputKey;
    result.remainsRunning = running;
    return result;
}

std::shared_ptr<LiveAndroidSession> AndroidMobileSessionHost::liveSession(ApplicationSessionID id) const {
    std::lock_guard lock(mutex_);
    const auto found = byID_.find(id);
    return found == byID_.end() ? nullptr : found->second;
}

void AndroidMobileSessionHost::drainOutput(const std::shared_ptr<LiveAndroidSession>& session) const {
    if (!session || !session->transport) return;
    while (auto chunk = session->transport->takeOutputChunk(64 * 1024)) {
        if (session->outputHandler == nil || chunk->data.empty()) continue;
        NSString* text = [[NSString alloc] initWithBytes:chunk->data.data()
                                                  length:chunk->data.size()
                                                encoding:NSUTF8StringEncoding];
        if (text.length > 0) session->outputHandler(text);
    }
}

void AndroidMobileSessionHost::startOutputPump(const std::shared_ptr<LiveAndroidSession>& session) {
    if (!session || session->outputPump != nil) return;
    dispatch_queue_t queue = dispatch_queue_create("dev.mosaic.android.output", DISPATCH_QUEUE_SERIAL);
    dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    std::weak_ptr<LiveAndroidSession> weak = session;
    dispatch_source_set_timer(source, DISPATCH_TIME_NOW, 16 * NSEC_PER_MSEC, 4 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(source, ^{
        if (auto current = weak.lock()) AndroidMobileSessionHost::shared().drainOutput(current);
    });
    session->outputPump = source;
    dispatch_resume(source);
}

void AndroidMobileSessionHost::stopOutputPump(const std::shared_ptr<LiveAndroidSession>& session) const {
    if (!session || session->outputPump == nil) return;
    dispatch_source_cancel(session->outputPump);
    session->outputPump = nil;
    drainOutput(session);
}

Status AndroidMobileSessionHost::ensureRuntime(const std::shared_ptr<LiveAndroidSession>& session) const {
    if (!session) return Status::error(mosaic::core::StatusCode::NotFound, "Android session is unavailable");
    std::lock_guard lock(session->runtimeMutex);
    if (session->runtime) return Status::ok();
    auto runtime = std::make_unique<mosaic::android::AndroidRuntimeSession>();
    auto status = mosaic::android::AndroidRuntimeSession::create(session->prepared, session->config, *runtime);
    if (!status) return status;
    session->runtime = std::move(runtime);
    return Status::ok();
}

Status AndroidMobileSessionHost::suspend(ApplicationSessionID id) {
    auto session = liveSession(id);
    if (!session) return Status::error(mosaic::core::StatusCode::NotFound, "Android session is unavailable");
    std::lock_guard lock(session->runtimeMutex);
    return session->runtime ? session->runtime->pause()
                            : Status::error(mosaic::core::StatusCode::InvalidFormat, "Android session has no live runtime");
}

Status AndroidMobileSessionHost::resume(ApplicationSessionID id) {
    auto session = liveSession(id);
    auto status = ensureRuntime(session);
    if (!status) return status;
    std::lock_guard lock(session->runtimeMutex);
    return session->runtime->resume();
}

Status AndroidMobileSessionHost::hibernate(ApplicationSessionID id) {
    auto session = liveSession(id);
    if (!session) return Status::error(mosaic::core::StatusCode::NotFound, "Android session is unavailable");
    std::lock_guard lock(session->runtimeMutex);
    if (!session->runtime) return Status::ok();
    auto status = session->runtime->terminate();
    if (status) session->runtime.reset();
    return status;
}

Status AndroidMobileSessionHost::terminateRuntime(ApplicationSessionID id) {
    auto session = liveSession(id);
    if (!session) return Status::error(mosaic::core::StatusCode::NotFound, "Android session is unavailable");
    std::lock_guard lock(session->runtimeMutex);
    if (!session->runtime) return Status::ok();
    auto status = session->runtime->terminate();
    if (status) session->runtime.reset();
    return status;
}

Status AndroidLifecycleBackend::suspend(const mosaic::runtime::ApplicationSessionSnapshot& session) {
    return host_->suspend(session.id);
}
Status AndroidLifecycleBackend::resume(const mosaic::runtime::ApplicationSessionSnapshot& session) {
    return host_->resume(session.id);
}
Status AndroidLifecycleBackend::hibernate(const mosaic::runtime::ApplicationSessionSnapshot& session) {
    return host_->hibernate(session.id);
}
Status AndroidLifecycleBackend::terminate(const mosaic::runtime::ApplicationSessionSnapshot& session,
                                          mosaic::runtime::SessionTerminationMode) {
    return host_->terminateRuntime(session.id);
}

void AndroidMobileSessionHost::forgetSession(const std::shared_ptr<LiveAndroidSession>& session) {
    if (!session) return;
    std::lock_guard lock(mutex_);
    byInputKey_.erase(session->inputKey);
    byID_.erase(session->id);
}

MOSAICGuestLaunchResult* AndroidMobileSessionHost::launch(
    NSString* packageRoot, void (^outputHandler)(NSString*),
    MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICLibraryManager* library = MOSAICLibraryManager.sharedManager;
    MOSAICLibraryEntry* entry = [library entryForBundlePath:packageRoot];
    if (entry == nil || !entry.androidApplication || entry.entryID.length == 0) {
        return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"),
                            MOSAICL(@"runtime.launch.android_requires_library_import"), nil, NO);
    }

    const std::string appKey = entry.entryID.UTF8String ?: "";
    if (auto existingID = sessions_->liveSessionForApp(appKey)) {
        auto current = liveSession(*existingID);
        auto snapshot = sessions_->session(*existingID);
        Status status = Status::ok();
        if (snapshot && (snapshot->state == mosaic::runtime::ApplicationSessionState::Suspended ||
                         snapshot->state == mosaic::runtime::ApplicationSessionState::Hibernated)) {
            status = sessions_->resume(*existingID);
        }
        if (status) status = workspace_.focusSession(*existingID);
        if (!status || !current) {
            return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"),
                                NSStringFromStatus(status), nil, NO);
        }
        return LaunchResult(YES, MOSAICL(@"runtime.launch.android_session_active"), @"",
                            [NSString stringWithUTF8String:current->inputKey.c_str()], YES);
    }

    NSURL* sharedRoot = MOSAICSharedVFSRootURL();
    NSURL* appData = [library appDataDirectoryForEntry:entry create:YES];
    if (sharedRoot == nil || appData == nil) {
        return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"),
                            MOSAICL(@"runtime.launch.android_vfs_unavailable"), nil, NO);
    }

    NSURL* apkURL = [[library bundleURLForEntry:entry]
        URLByAppendingPathComponent:entry.executablePath isDirectory:NO];
    mosaic::android::AndroidPreparedPackage prepared;
    auto status = mosaic::android::prepareAndroidRuntimePackage(
        std::filesystem::path(apkURL.fileSystemRepresentation), prepared);
    if (!status) {
        return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"),
                            NSStringFromStatus(status), nil, NO);
    }

    auto live = std::make_shared<LiveAndroidSession>();
    live->appKey = appKey;
    live->inputKey = std::string("android-") + NSUUID.UUID.UUIDString.lowercaseString.UTF8String;
    live->transport = std::make_shared<mosaic::process::ProcessTransport>();
    live->prepared = std::move(prepared);
    live->outputHandler = [outputHandler copy];
    live->terminationHandler = [terminationHandler copy];

    CGRect bounds = UIScreen.mainScreen.bounds;
    const uint32_t width = static_cast<uint32_t>(std::max<CGFloat>(1.0, std::round(bounds.size.width)));
    const uint32_t height = static_cast<uint32_t>(std::max<CGFloat>(1.0, std::round(bounds.size.height)));
    live->config.inputKey = live->inputKey;
    live->config.screenWidth = width;
    live->config.screenHeight = height;
    live->config.launcherFrame = {0.0, 0.0, static_cast<double>(width), static_cast<double>(height)};
    live->config.backend.sharedVfsRoot = sharedRoot.path.fileSystemRepresentation;
    live->config.backend.sharedStorageAccess = mosaic::android::AndroidSharedStorageAccess::ReadWrite;
    live->config.backend.appKey = appKey;
    live->config.backend.packageRoot = packageRoot.fileSystemRepresentation;
    live->config.backend.transport = live->transport;
    live->config.backend.windowServer = &windowServer_;
    NSURL* slotRoot = [sharedRoot URLByAppendingPathComponent:@".runtime/android-surfaces" isDirectory:YES];
    live->config.backend.surfaceSlotRoot = slotRoot.path.fileSystemRepresentation;

    ApplicationSessionID id = 0;
    status = sessions_->createSession(appKey, appData.path.fileSystemRepresentation, id);
    if (!status) return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"), NSStringFromStatus(status), nil, NO);
    live->id = id;
    {
        std::lock_guard lock(mutex_);
        byID_[id] = live;
        byInputKey_[live->inputKey] = id;
    }

    status = ensureRuntime(live);
    if (status) {
        std::lock_guard lock(live->runtimeMutex);
        status = live->runtime->launch();
        if (status && live->runtime->launcherWindow() != nullptr) {
            status = workspace_.attachWindow(id, live->runtime->launcherWindow()->windowID());
        }
    }
    if (status) status = sessions_->markRunning(id);
    if (status) status = workspace_.focusSession(id);
    drainOutput(live);
    if (!status) {
        (void)sessions_->markFailed(id, status.message);
        stopOutputPump(live);
        forgetSession(live);
        return LaunchResult(NO, MOSAICL(@"runtime.launch.guest_launch_failed"), NSStringFromStatus(status), nil, NO);
    }

    startOutputPump(live);
    return LaunchResult(YES, MOSAICL(@"runtime.launch.android_session_active"), @"",
                        [NSString stringWithUTF8String:live->inputKey.c_str()], YES);
}

bool AndroidMobileSessionHost::ownsInputKey(NSString* inputKey) const {
    if (inputKey.length == 0) return false;
    std::lock_guard lock(mutex_);
    return byInputKey_.contains(inputKey.UTF8String ?: "");
}

bool AndroidMobileSessionHost::requestTermination(NSString* inputKey, NSString*) {
    if (inputKey.length == 0) return false;
    ApplicationSessionID id = 0;
    std::shared_ptr<LiveAndroidSession> live;
    {
        std::lock_guard lock(mutex_);
        auto found = byInputKey_.find(inputKey.UTF8String ?: "");
        if (found == byInputKey_.end()) return false;
        id = found->second;
        auto sessionIt = byID_.find(id);
        if (sessionIt == byID_.end()) return false;
        live = sessionIt->second;
    }

    const auto status = sessions_->terminate(id);
    drainOutput(live);
    if (!status) return false;
    stopOutputPump(live);
    if (live->transport) live->transport->complete(0);
    MOSAICGuestTerminationHandler completion = live->terminationHandler;
    forgetSession(live);
    if (completion != nil) {
        completion(LaunchResult(YES, MOSAICL(@"runtime.launch.android_session_terminated"), @"", inputKey, NO));
    }
    return true;
}
}  // namespace

MOSAICGuestLaunchResult* MOSAICLaunchAndroidGuest(
    NSString* packageRoot, void (^outputHandler)(NSString*),
    MOSAICGuestTerminationHandler terminationHandler) {
    return AndroidMobileSessionHost::shared().launch(packageRoot, outputHandler, terminationHandler);
}

BOOL MOSAICAndroidGuestOwnsInputKey(NSString* inputKey) {
    return AndroidMobileSessionHost::shared().ownsInputKey(inputKey);
}

BOOL MOSAICAndroidRequestGuestTermination(NSString* inputKey, NSString* reason) {
    return AndroidMobileSessionHost::shared().requestTermination(inputKey, reason);
}
