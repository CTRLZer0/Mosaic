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

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {
using mosaic::core::Status;
using mosaic::runtime::ApplicationSessionID;

struct LiveAndroidSession {
    ApplicationSessionID id = 0;
    std::string inputKey;
    std::shared_ptr<mosaic::process::ProcessTransport> transport;
    std::unique_ptr<mosaic::android::AndroidRuntimeSession> runtime;
    std::mutex runtimeMutex;
    void (^outputHandler)(NSString*) = nil;
    MOSAICGuestTerminationHandler terminationHandler = nil;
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
    AndroidMobileSessionHost()
        : workspace_(windowServer_) {
        lifecycleBackend_ = std::make_shared<AndroidLifecycleBackend>(this);
        sessions_ = std::make_unique<mosaic::runtime::ApplicationSessionManager>(
            workspace_, lifecycleBackend_);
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
    Status terminate(ApplicationSessionID id);

private:
    std::shared_ptr<LiveAndroidSession> recordForID(ApplicationSessionID id) const {
        std::lock_guard lock(mutex_);
        const auto found = records_.find(id);
        return found == records_.end() ? nullptr : found->second;
    }

    std::shared_ptr<LiveAndroidSession> recordForInputKey(NSString* key) const {
        if (key.length == 0) return nullptr;
        const std::string requested(key.UTF8String ?: "");
        std::lock_guard lock(mutex_);
        for (const auto& [id, record] : records_) {
            (void)id;
            if (record != nullptr && record->inputKey == requested) return record;
        }
        return nullptr;
    }

    void drainOutput(const std::shared_ptr<LiveAndroidSession>& record) const;
    static MOSAICGuestLaunchResult* failureResult(NSDate* startedAt,
                                                   NSString* title,
                                                   const Status& status);

    mosaic::windowserver::WindowServer windowServer_;
    mosaic::windowserver::WorkspaceManager workspace_;
    std::shared_ptr<AndroidLifecycleBackend> lifecycleBackend_;
    std::unique_ptr<mosaic::runtime::ApplicationSessionManager> sessions_;
    mutable std::mutex mutex_;
    std::unordered_map<ApplicationSessionID, std::shared_ptr<LiveAndroidSession>> records_;
};

void AndroidMobileSessionHost::drainOutput(
    const std::shared_ptr<LiveAndroidSession>& record) const {
    if (record == nullptr || record->transport == nullptr || record->outputHandler == nil) return;
    while (auto chunk = record->transport->takeOutputChunk(64 * 1024)) {
        NSString* text = [[NSString alloc] initWithBytes:chunk->data.data()
                                                 length:chunk->data.size()
                                               encoding:NSUTF8StringEncoding];
        if (text.length > 0) record->outputHandler(text);
    }
}

MOSAICGuestLaunchResult* AndroidMobileSessionHost::failureResult(
    NSDate* startedAt, NSString* title, const Status& status) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    result.ran = NO;
    result.title = title ?: MOSAICL(@"runtime.launch.guest_launch_failed");
    result.message = status.message.empty()
        ? MOSAICL(@"errors.runtime_operation")
        : ([NSString stringWithUTF8String:status.message.c_str()] ?: MOSAICL(@"errors.runtime_operation"));
    result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    result.remainsRunning = NO;
    return result;
}

MOSAICGuestLaunchResult* AndroidMobileSessionHost::launch(
    NSString* packageRoot, void (^outputHandler)(NSString*),
    MOSAICGuestTerminationHandler terminationHandler) {
    NSDate* startedAt = [NSDate date];
    MOSAICLibraryEntry* entry =
        [MOSAICLibraryManager.sharedManager entryForBundlePath:packageRoot];
    if (entry == nil || !entry.androidApplication || entry.entryID.length == 0) {
        const auto status = Status::error(mosaic::core::StatusCode::InvalidFormat,
                                          "Android launch requires an installed Mosaic library entry");
        return failureResult(startedAt, MOSAICL(@"runtime.launch.guest_launch_failed"), status);
    }

    const std::string appKey(entry.entryID.UTF8String ?: "");
    if (const auto live = sessions_->liveSessionForApp(appKey); live.has_value()) {
        auto record = recordForID(*live);
        if (record != nullptr) {
            if (outputHandler != nil) record->outputHandler = [outputHandler copy];
            (void)workspace_.showSession(*live);
            (void)workspace_.focusSession(*live);
            MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
            result.ran = YES;
            result.title = MOSAICL(@"runtime.launch.android_guest_running");
            result.message = MOSAICL(@"runtime.launch.android_guest_already_running");
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            result.inputKey = [NSString stringWithUTF8String:record->inputKey.c_str()];
            result.remainsRunning = YES;
            return result;
        }
    }

    NSError* vfsError = nil;
    if (!MOSAICEnsureSharedVFSLayout(&vfsError)) {
        const std::string message = vfsError.localizedDescription.UTF8String ?: "shared VFS unavailable";
        return failureResult(startedAt, MOSAICL(@"runtime.launch.guest_launch_failed"),
            Status::error(mosaic::core::StatusCode::InternalError, message));
    }
    NSURL* sharedRoot = MOSAICSharedVFSRootURL();
    NSURL* apkURL = [[NSURL fileURLWithPath:packageRoot isDirectory:YES]
        URLByAppendingPathComponent:entry.executablePath isDirectory:NO];
    if (sharedRoot == nil || ![NSFileManager.defaultManager isReadableFileAtPath:apkURL.path]) {
        return failureResult(startedAt, MOSAICL(@"runtime.launch.guest_launch_failed"),
            Status::error(mosaic::core::StatusCode::NotFound,
                          "installed Android package is unavailable"));
    }

    auto transport = std::make_shared<mosaic::process::ProcessTransport>();
    mosaic::android::AndroidRuntimeSessionConfig config;
    config.backend.sharedVfsRoot = sharedRoot.path.fileSystemRepresentation;
    config.backend.appKey = appKey;
    config.backend.packageName = entry.bundleIdentifier.UTF8String ?: "";
    config.backend.packageRoot = packageRoot.fileSystemRepresentation;
    config.backend.transport = transport;
    config.backend.windowServer = &windowServer_;

    NSString* accessKey = [NSString stringWithFormat:@"MOSAICAndroidSharedStorageAccess.%@", entry.entryID];
    id storedAccess = [NSUserDefaults.standardUserDefaults objectForKey:accessKey];
    NSInteger access = storedAccess != nil ? [storedAccess integerValue] : 2;
    config.backend.sharedStorageAccess = access <= 0
        ? mosaic::android::AndroidSharedStorageAccess::None
        : (access == 1 ? mosaic::android::AndroidSharedStorageAccess::ReadOnly
                       : mosaic::android::AndroidSharedStorageAccess::ReadWrite);
