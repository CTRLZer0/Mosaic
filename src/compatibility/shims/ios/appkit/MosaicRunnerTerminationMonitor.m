/*
 * Mosaic — isolated runner termination monitor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: observes generation-bound process-stop requests outside the guest UI run loop.
 * Changelog:
 * - 2026-08-29: self-arm after trusted runner environment becomes available.
 * - 2026-08-29: make monitor idempotent and explicitly armable after trusted env setup.
 * - 2026-08-29: initial cold-runner termination monitor.
 */
#import <Foundation/Foundation.h>

#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static dispatch_source_t MosaicRunnerTerminationTimer;
static dispatch_source_t MosaicRunnerTerminationBootstrapTimer;
static NSObject* MosaicRunnerTerminationLock;

static void MosaicEnsureTerminationLock(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicRunnerTerminationLock = [[NSObject alloc] init]; });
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

/// Public inside MosaicAppKitCompat so the runner may arm the monitor explicitly
/// after trusted environment setup. It is also safe to call repeatedly: early
/// framework loading simply returns until the exact slot/generation exists.
void MosaicInstallRunnerTerminationMonitor(void) {
    MosaicEnsureTerminationLock();
    @synchronized(MosaicRunnerTerminationLock) {
        if (MosaicRunnerTerminationTimer != nil) return;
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
            NSURL* requestURL = [[[[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests"
                                                            isDirectory:YES]
                URLByAppendingPathComponent:inputKey isDirectory:YES]
                URLByAppendingPathComponent:@"terminate.request"] standardizedURL];
            NSURL* responseURL = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner/responses"
                                                             isDirectory:YES]
                URLByAppendingPathComponent:inputKey] URLByAppendingPathExtension:@"plist"];

            dispatch_queue_t queue = dispatch_queue_create(
                "dev.mosaic.runner.termination-monitor", DISPATCH_QUEUE_SERIAL);
            dispatch_source_t timer = dispatch_source_create(
                DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
            if (timer == nil) return;
            dispatch_source_set_timer(timer,
                dispatch_time(DISPATCH_TIME_NOW, (int64_t)(150 * NSEC_PER_MSEC)),
                (uint64_t)(150 * NSEC_PER_MSEC),
                (uint64_t)(20 * NSEC_PER_MSEC));
            dispatch_source_set_event_handler(timer, ^{
                @autoreleasepool {
                    NSData* payload = [NSData dataWithContentsOfURL:requestURL
                                                            options:NSDataReadingMappedIfSafe error:nil];
                    if (payload == nil) return;
                    if (payload.length > 4096) payload = [payload subdataWithRange:NSMakeRange(0, 4096)];
                    NSString* reason = [[NSString alloc] initWithData:payload encoding:NSUTF8StringEncoding];
                    if (reason.length == 0) reason = @"Terminazione richiesta da Mosaic.";

                    NSDictionary* terminal = @{
                        @"state" : @"terminated",
                        @"title" : @"Guest terminato da Mosaic",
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

                    fprintf(stderr,
                        "[MosaicRunner] controlled termination Slot%llu generation %llu: %s\n",
                        slot, generation, reason.UTF8String ?: "requested");
                    fflush(NULL);
                    _exit(0);
                }
            });
            MosaicRunnerTerminationTimer = timer;
            if (MosaicRunnerTerminationBootstrapTimer != nil) {
                dispatch_source_cancel(MosaicRunnerTerminationBootstrapTimer);
                MosaicRunnerTerminationBootstrapTimer = nil;
            }
            dispatch_resume(timer);
        }
    }
}

static void MosaicInstallTerminationBootstrap(void) {
    MosaicEnsureTerminationLock();
    @synchronized(MosaicRunnerTerminationLock) {
        if (MosaicRunnerTerminationTimer != nil || MosaicRunnerTerminationBootstrapTimer != nil) return;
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
    if (MosaicRunnerTerminationTimer == nil) MosaicInstallTerminationBootstrap();
}
