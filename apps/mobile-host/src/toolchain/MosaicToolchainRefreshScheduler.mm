/*
 * Mosaic — toolchain source background refresh scheduler implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Best-effort BGAppRefresh execution and rescheduling for toolchain sources.
 * Changelog:
 * - 2026-08-29: reschedule when persistent source preferences change.
 * - 2026-08-29: add minimum retry spacing and suppress deprecated-submit warnings.
 * - 2026-08-29: initial scheduler.
 */
#import "MosaicToolchainRefreshScheduler.h"

#import <BackgroundTasks/BackgroundTasks.h>

#import "MosaicRuntimeUpdateService.h"
#import "MosaicToolchainManager.h"

NSString* const MOSAICToolchainRefreshTaskIdentifier = @"dev.mosaic.Mobile.toolchain-refresh";
static const NSTimeInterval kMinimumBackgroundRetryDelay = 15.0 * 60.0;

@implementation MosaicToolchainRefreshScheduler

+ (void)registerScheduler {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        BOOL registered = [BGTaskScheduler.sharedScheduler
            registerForTaskWithIdentifier:MOSAICToolchainRefreshTaskIdentifier
            usingQueue:nil
            launchHandler:^(__kindof BGTask* task) {
            if (![task isKindOfClass:BGAppRefreshTask.class]) {
                [task setTaskCompletedWithSuccess:NO];
                return;
            }

            __block BOOL completed = NO;
            void (^finish)(BOOL) = ^(BOOL success) {
                @synchronized(task) {
                    if (completed) return;
                    completed = YES;
                }
                [task setTaskCompletedWithSuccess:success];
            };

            task.expirationHandler = ^{
                finish(NO);
            };

            [MosaicToolchainManager.sharedManager
                synchronizeAutomaticPackagesWithCompletion:^(NSArray<NSError*>* errors) {
                finish(errors.count == 0);
                [self scheduleNextRefresh];
            }];
        }];
        if (!registered) {
            NSLog(@"[MosaicToolchains] BGAppRefresh registration rejected for %@",
                  MOSAICToolchainRefreshTaskIdentifier);
        }

        [NSNotificationCenter.defaultCenter
            addObserverForName:NSUserDefaultsDidChangeNotification
                        object:NSUserDefaults.standardUserDefaults
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(__unused NSNotification* notification) {
            [self scheduleNextRefresh];
        }];
    });
}

+ (void)scheduleNextRefresh {
    NSDate* due = MosaicRuntimeUpdateService.sharedService.nextPeriodicCheckDate;
    if (due == nil) return;

    NSDate* minimum = [NSDate dateWithTimeIntervalSinceNow:kMinimumBackgroundRetryDelay];
    if ([due compare:minimum] == NSOrderedAscending) due = minimum;

    // Resubmitting the same BGAppRefresh identifier replaces the existing
    // pending request, so no explicit cancel is necessary.
    BGAppRefreshTaskRequest* request = [[BGAppRefreshTaskRequest alloc]
        initWithIdentifier:MOSAICToolchainRefreshTaskIdentifier];
    request.earliestBeginDate = due;

    NSError* error = nil;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    BOOL submitted = [BGTaskScheduler.sharedScheduler submitTaskRequest:request error:&error];
#pragma clang diagnostic pop
    if (!submitted) {
        NSLog(@"[MosaicToolchains] failed to schedule periodic source refresh: %@",
              error.localizedDescription);
    }
}

@end
