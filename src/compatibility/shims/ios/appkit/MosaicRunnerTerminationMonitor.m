/*
 * Mosaic — isolated runner termination monitor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: observes generation-bound process-stop requests outside the guest UI run loop.
 * Changelog:
 * - 2026-08-31: add a generation-bound Darwin wake-up alongside vnode monitoring.
 * - 2026-08-29: replace steady-state polling with a vnode-driven control source.
 * - 2026-08-29: self-arm after trusted runner environment becomes available.
 * - 2026-08-29: make monitor idempotent and explicitly armable after trusted env setup.
 * - 2026-08-29: initial cold-runner termination monitor.
 */
#import <Foundation/Foundation.h>

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <notify.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static dispatch_source_t MosaicRunnerTerminationSource;
static dispatch_source_t MosaicRunnerTerminationBootstrapTimer;
static int MosaicRunnerTerminationNotifyToken = -1;
static NSObject* MosaicRunnerTerminationLock;
static NSExtensionContext* MosaicRunnerTerminationExtensionContext;

static void MosaicEnsureTerminationLock(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicRunnerTerminationLock = [[NSObject alloc] init]; });
}

void mosaic_appkit_runner_set_extension_context(void* opaqueContext) {
    MosaicEnsureTerminationLock();
    @synchronized(MosaicRunnerTerminationLock) {
        MosaicRunnerTerminationExtensionContext = opaqueContext != NULL
            ? (__bridge NSExtensionContext*)opaqueContext : nil;
    }
}

static BOOL MosaicCompleteRunnerExtensionContext(void) {
    MosaicEnsureTerminationLock();
    NSExtensionContext* context = nil;
    @synchronized(MosaicRunnerTerminationLock) {
        context = MosaicRunnerTerminationExtensionContext;
        MosaicRunnerTerminationExtensionContext = nil;
    }
    if (context == nil) return NO;
    [context completeRequestReturningItems:nil completionHandler:nil];
    return YES;
}

static NSString* MosaicTerminationEnvironmentString(const char* name) {
    const char* value = getenv(name);
    if (value == NULL || value[0] == '\0') return nil;
    return [NSString stringWithUTF8String:value];
}

static BOOL MosaicTerminationSafeKey(NSString* value) {
    if (value.length == 0 || value.length > 160) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    return [value rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

static int MosaicTerminationOpenDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    int fd = openat(parentFD, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st = {};
    if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int MosaicTerminationOpenRequestDirectory(NSURL* groupURL, NSString* inputKey) {
    int groupFD = open(groupURL.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return -1;
    int runnerFD = MosaicTerminationOpenDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return -1;
    int requestsFD = MosaicTerminationOpenDirectoryAt(runnerFD, "requests");
    close(runnerFD);
    if (requestsFD < 0) return -1;
    int sessionFD = MosaicTerminationOpenDirectoryAt(requestsFD, inputKey.UTF8String);
    close(requestsFD);
    return sessionFD;
}

static void MosaicConsumeTerminationRequest(int requestDirectoryFD,
                                            NSURL* responseURL,
                                            unsigned long long slot,
                                            unsigned long long generation) {
    int fd = openat(requestDirectoryFD, "terminate.request",
                    O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;

    uint8_t bytes[4096];
    ssize_t count = read(fd, bytes, sizeof(bytes));
    close(fd);
    if (count < 0) return;
    NSData* payload = [NSData dataWithBytes:bytes length:(NSUInteger)count];
    NSString* reason = [[NSString alloc] initWithData:payload encoding:NSUTF8StringEncoding];
    if (reason.length == 0) reason = @"Termination requested by Mosaic.";

    NSDictionary* terminal = @{
        @"state" : @"terminated",
        @"title" : @"Guest Terminated da Mosaic",
        @"message" : reason,
        @"duration" : @0.0,
        @"runnerSlot" : @(slot),
        @"runnerGeneration" : @(generation),
    };
    NSError* error = nil;
    NSData* response = [NSPropertyListSerialization
        dataWithPropertyList:terminal
                      format:NSPropertyListBinaryFormat_v1_0
                     options:0 error:&error];
    if (response == nil) return;
    [NSFileManager.defaultManager
        createDirectoryAtURL:responseURL.URLByDeletingLastPathComponent
  withIntermediateDirectories:YES attributes:nil error:nil];
    if (![response writeToURL:responseURL options:NSDataWritingAtomic error:&error]) return;

    const BOOL completedContext = MosaicCompleteRunnerExtensionContext();
    fprintf(stderr,
        "[MosaicRunner] controlled termination Slot%llu generation %llu: %s\n",
        slot, generation, reason.UTF8String ?: "requested");
    if (!completedContext) {
        fprintf(stderr,
            "[MosaicRunner] termination context unavailable; forcing process exit\n");
    }
    fflush(NULL);
    _exit(0);
}

/// Public inside MosaicAppKitCompat so the runner may arm the monitor explicitly
/// after trusted environment setup. It is also safe to call repeatedly: early
/// framework loading simply returns until the exact slot/generation exists.
void MosaicInstallRunnerTerminationMonitor(void) {
    MosaicEnsureTerminationLock();
    @synchronized(MosaicRunnerTerminationLock) {
        if (MosaicRunnerTerminationSource != nil) return;
        @autoreleasepool {
            NSString* appGroup = MosaicTerminationEnvironmentString("MOSAIC_RUNNER_APP_GROUP");
            NSString* inputKey = MosaicTerminationEnvironmentString("MOSAIC_GUEST_FRAME_KEY");
            NSString* slotText = MosaicTerminationEnvironmentString("MOSAIC_RUNNER_SLOT");
            NSString* generationText = MosaicTerminationEnvironmentString("MOSAIC_RUNNER_GENERATION");
            if (appGroup.length == 0 || !MosaicTerminationSafeKey(inputKey) ||
                slotText.length == 0 || generationText.length == 0) return;

            char* slotEnd = NULL;
            char* generationEnd = NULL;
            unsigned long long slot = strtoull(slotText.UTF8String, &slotEnd, 10);
            unsigned long long generation = strtoull(generationText.UTF8String, &generationEnd, 10);
            if (slotEnd == NULL || *slotEnd != '\0' || generationEnd == NULL || *generationEnd != '\0' ||
                slot > 3 || generation == 0) return;

            NSString* expectedGroup = [NSString stringWithFormat:@"group.dev.mosaic.runner.slot%llu", slot];
            NSString* expectedPrefix = [NSString stringWithFormat:@"s%llu-g%llu-", slot, generation];
            if (![appGroup isEqualToString:expectedGroup] || ![inputKey hasPrefix:expectedPrefix]) return;

            NSURL* groupURL = [NSFileManager.defaultManager
                containerURLForSecurityApplicationGroupIdentifier:appGroup];
            if (groupURL == nil) return;
            int requestDirectoryFD = MosaicTerminationOpenRequestDirectory(groupURL, inputKey);
            if (requestDirectoryFD < 0) return;

            NSURL* responseURL = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner/responses"
                                                             isDirectory:YES]
                URLByAppendingPathComponent:inputKey] URLByAppendingPathExtension:@"plist"];
            dispatch_queue_t queue = dispatch_queue_create(
                "dev.mosaic.runner.termination-monitor", DISPATCH_QUEUE_SERIAL);
            dispatch_source_t source = dispatch_source_create(
                DISPATCH_SOURCE_TYPE_VNODE,
                (uintptr_t)requestDirectoryFD,
                DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND |
                    DISPATCH_VNODE_RENAME | DISPATCH_VNODE_DELETE,
                queue);
            if (source == nil) {
                close(requestDirectoryFD);
                return;
            }
            dispatch_source_set_event_handler(source, ^{
                @autoreleasepool {
                    MosaicConsumeTerminationRequest(requestDirectoryFD, responseURL, slot, generation);
                }
            });
            dispatch_source_set_cancel_handler(source, ^{
                close(requestDirectoryFD);
            });
            MosaicRunnerTerminationSource = source;
            NSString* wakeName = [@"dev.mosaic.terminate." stringByAppendingString:inputKey];
            const int notifyStatus = notify_register_dispatch(
                wakeName.UTF8String,
                &MosaicRunnerTerminationNotifyToken,
                queue,
                ^(int token) {
                    (void)token;
                    @autoreleasepool {
                        MosaicConsumeTerminationRequest(
                            requestDirectoryFD, responseURL, slot, generation);
                    }
                });
            if (notifyStatus != NOTIFY_STATUS_OK) {
                MosaicRunnerTerminationNotifyToken = -1;
            }
            if (MosaicRunnerTerminationBootstrapTimer != nil) {
                dispatch_source_cancel(MosaicRunnerTerminationBootstrapTimer);
                MosaicRunnerTerminationBootstrapTimer = nil;
            }
            dispatch_resume(source);

            // Close the create-before-watch race: if the host published the
            // request immediately after beginExtensionRequest, consume it now.
            dispatch_async(queue, ^{
                @autoreleasepool {
                    MosaicConsumeTerminationRequest(requestDirectoryFD, responseURL, slot, generation);
                }
            });
        }
    }
}

static void MosaicInstallTerminationBootstrap(void) {
    MosaicEnsureTerminationLock();
    @synchronized(MosaicRunnerTerminationLock) {
        if (MosaicRunnerTerminationSource != nil || MosaicRunnerTerminationBootstrapTimer != nil) return;
        dispatch_queue_t queue = dispatch_queue_create(
            "dev.mosaic.runner.termination-bootstrap", DISPATCH_QUEUE_SERIAL);
        dispatch_source_t bootstrap = dispatch_source_create(
            DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
        if (bootstrap == nil) return;
        dispatch_source_set_timer(bootstrap,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(100 * NSEC_PER_MSEC)),
            (uint64_t)(250 * NSEC_PER_MSEC),
            (uint64_t)(50 * NSEC_PER_MSEC));
        dispatch_source_set_event_handler(bootstrap, ^{
            MosaicInstallRunnerTerminationMonitor();
        });
        MosaicRunnerTerminationBootstrapTimer = bootstrap;
        dispatch_resume(bootstrap);
    }
}

__attribute__((constructor))
static void MosaicRunnerTerminationMonitorConstructor(void) {
    MosaicInstallRunnerTerminationMonitor();
    if (MosaicRunnerTerminationSource == nil) MosaicInstallTerminationBootstrap();
}
