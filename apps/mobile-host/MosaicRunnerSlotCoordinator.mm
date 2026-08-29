/*
 * Mosaic — iOS isolated runner-slot coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generation-bound runner leases, packaging checks and slot sanitization.
 * Changelog:
 * - 2026-08-30: expose immutable slot state/packaging diagnostics.
 * - 2026-08-29: quarantine ambiguous terminations without sanitizing/reusing the slot.
 * - 2026-08-28: fix packaging probe generation construction.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicRunnerSlotCoordinator.h"

#include <memory>

#include <mosaic/process/RunnerSlotPool.h>

NS_ASSUME_NONNULL_BEGIN

static NSError* MOSAICRunnerSlotError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.runner.slots"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: @"Runner slot error"}];
}

static NSString* MOSAICRunnerSlotStateName(mosaic::process::RunnerSlotState state) {
    switch (state) {
        case mosaic::process::RunnerSlotState::Ready: return @"ready";
        case mosaic::process::RunnerSlotState::Leased: return @"leased";
        case mosaic::process::RunnerSlotState::NeedsSanitization: return @"needsSanitization";
    }
    return @"unknown";
}

@implementation MOSAICRunnerLease

- (instancetype)init {
    self = [super init];
    if (self) {
        _appKey = @"";
        _extensionIdentifier = @"";
        _appGroupIdentifier = @"";
    }
    return self;
}

- (id)copyWithZone:(NSZone* _Nullable)zone {
    MOSAICRunnerLease* copy = [[[self class] allocWithZone:zone] init];
    copy.slotIndex = self.slotIndex;
    copy.generation = self.generation;
    copy.appKey = self.appKey;
    copy.extensionIdentifier = self.extensionIdentifier;
    copy.appGroupIdentifier = self.appGroupIdentifier;
    return copy;
}

@end

@interface MOSAICRunnerSlotCoordinator () {
    std::unique_ptr<mosaic::process::RunnerSlotPool> _pool;
}
@property(nonatomic, strong) dispatch_queue_t queue;
@end

@implementation MOSAICRunnerSlotCoordinator

+ (instancetype)sharedCoordinator {
    static MOSAICRunnerSlotCoordinator* coordinator;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        coordinator = [[MOSAICRunnerSlotCoordinator alloc] initPrivate];
    });
    return coordinator;
}

- (instancetype)initPrivate {
    self = [super init];
    if (!self) return nil;
    _queue = dispatch_queue_create("dev.mosaic.runner.slot-coordinator", DISPATCH_QUEUE_SERIAL);
    _pool = std::make_unique<mosaic::process::RunnerSlotPool>(4);
    return self;
}

- (instancetype)init {
    return [MOSAICRunnerSlotCoordinator sharedCoordinator];
}

- (NSUInteger)capacity {
    __block NSUInteger result = 0;
    dispatch_sync(self.queue, ^{
        result = (NSUInteger)_pool->capacity();
    });
    return result;
}

- (MOSAICRunnerLease*)objectFromLease:(const mosaic::process::RunnerSlotLease&)lease
                                appKey:(NSString*)appKey {
    MOSAICRunnerLease* object = [[MOSAICRunnerLease alloc] init];
    object.slotIndex = lease.index;
    object.generation = lease.generation;
    object.appKey = appKey ?: @"";
    object.extensionIdentifier = [NSString stringWithUTF8String:lease.extensionIdentifier.c_str()] ?: @"";
    object.appGroupIdentifier = [NSString stringWithUTF8String:lease.appGroupIdentifier.c_str()] ?: @"";
    return object;
}

- (mosaic::process::RunnerSlotLease)nativeLease:(MOSAICRunnerLease*)lease {
    mosaic::process::RunnerSlotLease native;
    native.index = lease.slotIndex;
    native.generation = lease.generation;
    // The public lease fields may use the legacy single-runner identity when
    // development provisioning lacks the four slot profiles. The native pool
    // still owns the canonical slot identity and must receive those values for
    // generation-safe release/quarantine bookkeeping.
    native.extensionIdentifier = [NSString stringWithFormat:
        @"dev.mosaic.Mobile.MosaicAOT.Slot%lu", (unsigned long)lease.slotIndex].UTF8String ?: "";
    native.appGroupIdentifier = [NSString stringWithFormat:
        @"group.dev.mosaic.runner.slot%lu", (unsigned long)lease.slotIndex].UTF8String ?: "";
    return native;
}

- (BOOL)extensionExistsForIdentifier:(NSString*)identifier {
    NSString* plugInsPath = NSBundle.mainBundle.builtInPlugInsPath;
    NSArray<NSString*>* entries = plugInsPath.length > 0
        ? [NSFileManager.defaultManager contentsOfDirectoryAtPath:plugInsPath error:nil]
        : @[];
    for (NSString* entry in entries) {
        if (![entry.pathExtension.lowercaseString isEqualToString:@"appex"]) continue;
        NSBundle* bundle = [NSBundle bundleWithPath:[plugInsPath stringByAppendingPathComponent:entry]];
        if ([bundle.bundleIdentifier isEqualToString:identifier]) return YES;
    }
    return NO;
}

- (BOOL)leasePackagingAccessible:(MOSAICRunnerLease*)lease {
    if (lease.appGroupIdentifier.length == 0 || lease.extensionIdentifier.length == 0) return NO;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:lease.appGroupIdentifier];
    return groupURL != nil && [self extensionExistsForIdentifier:lease.extensionIdentifier];
}

- (nullable MOSAICRunnerLease*)acquireLeaseForAppKey:(NSString*)appKey
                                               error:(NSError**)error {
    if (appKey.length == 0) {
        if (error != NULL) *error = MOSAICRunnerSlotError(1, @"Runner lease requires a stable app key.");
        return nil;
    }

    __block MOSAICRunnerLease* result = nil;
    __block NSError* failure = nil;
    dispatch_sync(self.queue, ^{
        mosaic::process::RunnerSlotLease native;
        const mosaic::core::Status status = _pool->acquire(appKey.UTF8String ?: "", native);
        if (!status) {
            failure = MOSAICRunnerSlotError(2,
                [NSString stringWithUTF8String:status.message.c_str()] ?: @"No clean runner slot available.");
            return;
        }
        MOSAICRunnerLease* candidate = [self objectFromLease:native appKey:appKey];
        if (![self leasePackagingAccessible:candidate]) {
            // Development profiles created before the isolated-slot rollout
            // contain only the legacy shared group and MosaicAOT appex. Keep
            // that single-runner path usable (capacity is already reduced to
            // one because strict packaging is unavailable) while preserving
            // the pool's canonical slot/generation identity above.
            MOSAICRunnerLease* legacy = [candidate copy];
            legacy.extensionIdentifier = @"dev.mosaic.Mobile.MosaicAOT";
            legacy.appGroupIdentifier = @"group.dev.mosaic.shared";
            if ([self leasePackagingAccessible:legacy]) {
                result = legacy;
                return;
            }
            // No extension request was started, therefore this speculative
            // lease has no guest-controlled state and can return to Ready.
            (void)_pool->release(native);
            (void)_pool->markSanitized(native);
            failure = MOSAICRunnerSlotError(3,
                [NSString stringWithFormat:@"Runner slot %lu is not packaged/entitled (%@ / %@).",
                 (unsigned long)candidate.slotIndex,
                 candidate.extensionIdentifier,
                 candidate.appGroupIdentifier]);
            return;
        }
        result = candidate;
    });
    if (result == nil && error != NULL) *error = failure;
    return result;
}

- (void)releaseLease:(MOSAICRunnerLease*)lease
          completion:(void (^_Nullable)(NSError* _Nullable error))completion {
    if (lease == nil || lease.generation == 0) {
        if (completion != nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(MOSAICRunnerSlotError(4, @"Invalid runner lease."));
            });
        }
        return;
    }

    MOSAICRunnerLease* immutableLease = [lease copy];
    dispatch_async(self.queue, ^{
        const mosaic::process::RunnerSlotLease native = [self nativeLease:immutableLease];
        const mosaic::core::Status released = _pool->release(native);
        if (!released) {
            NSError* releaseError = MOSAICRunnerSlotError(5,
                [NSString stringWithUTF8String:released.message.c_str()] ?: @"Runner release failed.");
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion != nil) completion(releaseError);
            });
            return;
        }

        NSURL* groupURL = [NSFileManager.defaultManager
            containerURLForSecurityApplicationGroupIdentifier:immutableLease.appGroupIdentifier];
        NSError* wipeError = nil;
        if (groupURL == nil) {
            wipeError = MOSAICRunnerSlotError(6, @"Runner app-group is not accessible during sanitization.");
        } else {
            NSURL* runnerRoot = [groupURL URLByAppendingPathComponent:@"MosaicRunner"
                                                          isDirectory:YES];
            if ([NSFileManager.defaultManager fileExistsAtPath:runnerRoot.path]) {
                [NSFileManager.defaultManager removeItemAtURL:runnerRoot error:&wipeError];
            }
            if (wipeError == nil) {
                [NSFileManager.defaultManager createDirectoryAtURL:runnerRoot
                                       withIntermediateDirectories:YES
                                                        attributes:nil
                                                             error:&wipeError];
            }
        }

        NSError* finalError = wipeError;
        if (wipeError == nil) {
            const mosaic::core::Status sanitized = _pool->markSanitized(native);
            if (!sanitized) {
                finalError = MOSAICRunnerSlotError(7,
                    [NSString stringWithUTF8String:sanitized.message.c_str()] ?: @"Runner sanitization generation mismatch.");
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion != nil) completion(finalError);
        });
    });
}

- (void)quarantineLease:(MOSAICRunnerLease*)lease {
    if (lease == nil || lease.generation == 0) return;
    MOSAICRunnerLease* immutableLease = [lease copy];
    dispatch_async(self.queue, ^{
        const mosaic::process::RunnerSlotLease native = [self nativeLease:immutableLease];
        // release() moves Leased -> NeedsSanitization. Deliberately do not wipe
        // the group and do not call markSanitized(): host timeout/cancellation
        // does not prove PlugInKit terminated the process, so any reuse could
        // race a still-live guest in the same OS sandbox identity.
        const mosaic::core::Status quarantined = _pool->release(native);
        if (!quarantined) {
            NSLog(@"[MosaicRunner] unable to quarantine slot %lu generation %llu: %s",
                  (unsigned long)immutableLease.slotIndex,
                  (unsigned long long)immutableLease.generation,
                  quarantined.message.c_str());
        }
    });
}

- (BOOL)isStrictSlotPackagingAvailable {
    __block BOOL available = YES;
    dispatch_sync(self.queue, ^{
        for (const auto& slot : _pool->snapshot()) {
            MOSAICRunnerLease* lease = [[MOSAICRunnerLease alloc] init];
            lease.slotIndex = slot.index;
            lease.generation = slot.generation != 0 ? slot.generation : 1;
            lease.extensionIdentifier = [NSString stringWithUTF8String:slot.extensionIdentifier.c_str()] ?: @"";
            lease.appGroupIdentifier = [NSString stringWithUTF8String:slot.appGroupIdentifier.c_str()] ?: @"";
            if (![self leasePackagingAccessible:lease]) {
                available = NO;
                break;
            }
        }
    });
    return available;
}

- (NSArray<NSDictionary<NSString*, id>*>*)diagnosticSnapshot {
    __block NSMutableArray<NSDictionary<NSString*, id>*>* result = [NSMutableArray array];
    dispatch_sync(self.queue, ^{
        const auto snapshot = _pool->snapshot();
        result = [NSMutableArray arrayWithCapacity:snapshot.size()];
        for (const auto& slot : snapshot) {
            MOSAICRunnerLease* lease = [[MOSAICRunnerLease alloc] init];
            lease.slotIndex = slot.index;
            lease.generation = slot.generation != 0 ? slot.generation : 1;
            lease.extensionIdentifier = [NSString stringWithUTF8String:slot.extensionIdentifier.c_str()] ?: @"";
            lease.appGroupIdentifier = [NSString stringWithUTF8String:slot.appGroupIdentifier.c_str()] ?: @"";
            NSString* appKey = slot.appKey.has_value()
                ? ([NSString stringWithUTF8String:slot.appKey->c_str()] ?: @"") : @"";
            [result addObject:@{
                @"index" : @(slot.index),
                @"generation" : @(slot.generation),
                @"state" : MOSAICRunnerSlotStateName(slot.state),
                @"appKey" : appKey,
                @"extensionIdentifier" : lease.extensionIdentifier,
                @"appGroupIdentifier" : lease.appGroupIdentifier,
                @"packagingAccessible" : @([self leasePackagingAccessible:lease]),
            }];
        }
    });
    return [result copy];
}

@end

NS_ASSUME_NONNULL_END
