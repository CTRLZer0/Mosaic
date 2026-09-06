/*
 * Mosaic — Device Lab experiment adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: one-at-a-time remote experiment execution with bounded argv/logs and
 * generation-bound termination through MosaicLaunch.
 * Changelog:
 * - 2026-08-30: initial implementation.
 */
#import "MosaicDeviceLabExperimentBridge.h"

#import "MosaicLaunch.h"
#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

namespace {

static const NSUInteger kMaximumArguments = 64;
static const NSUInteger kMaximumArgumentBytes = 16 * 1024;
static const NSUInteger kMaximumArgumentBytesTotal = 64 * 1024;
static const NSUInteger kMaximumRuntimeSeconds = 900;
// NSString.length is UTF-16 units. Capping at 256 Ki units keeps worst-case
// UTF-8 output below the 1 MiB protocol budget while avoiding split UTF-8 data.
static const NSUInteger kMaximumLogUnits = 256 * 1024;
static BOOL gExperimentActive = NO;

NSDictionary<NSString*, id>* ExperimentFailure(NSString* title, NSString* message) {
    return @{
        @"succeeded" : @NO,
        @"title" : title ?: MOSAICL(@"device_lab.experiment.failed"),
        @"message" : message ?: MOSAICL(@"settings.core.unknown_error"),
        @"duration" : @0,
        @"runtimeLog" : @"",
        @"logTruncated" : @NO,
    };
}

BOOL ValidateArguments(NSArray<NSString*>* arguments, NSString** reason) {
    if (arguments.count > kMaximumArguments) {
        if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.too_many_arguments");
        return NO;
    }
    NSUInteger total = 0;
    for (id value in arguments) {
        if (![value isKindOfClass:NSString.class]) {
            if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.arguments_must_be_strings");
            return NO;
        }
        NSString* argument = (NSString*)value;
        if ([argument rangeOfString:@"\0"].location != NSNotFound) {
            if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.invalid_nul");
            return NO;
        }
        const NSUInteger bytes = [argument lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (bytes > kMaximumArgumentBytes || total > kMaximumArgumentBytesTotal - MIN(bytes, kMaximumArgumentBytesTotal)) {
            if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.argument_too_large");
            return NO;
        }
        total += bytes;
        if (total > kMaximumArgumentBytesTotal) {
            if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.arguments_total_too_large");
            return NO;
        }
    }
    return YES;
}

MOSAICLibraryEntry* FindApplication(NSString* identifier, NSString** reason) {
    if (identifier.length == 0 || identifier.lengthOfBytesUsingEncoding:NSUTF8StringEncoding > 512) {
        if (reason != NULL) *reason = MOSAICL(@"device_lab.experiment.invalid_application_id");
        return nil;
    }
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    for (MOSAICLibraryEntry* entry in apps) {
        if ([entry.entryID isEqualToString:identifier]) return entry;
    }
    NSMutableArray<MOSAICLibraryEntry*>* matches = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in apps) {
        if ([entry.bundleIdentifier isEqualToString:identifier]) [matches addObject:entry];
    }
    if (matches.count == 1) return matches.firstObject;
    if (reason != NULL) {
        *reason = matches.count == 0
            ? MOSAICL(@"device_lab.experiment.application_not_found")
            : MOSAICL(@"device_lab.experiment.ambiguous_application");
    }
    return nil;
}

}  // namespace

@interface MOSAICBoundedExperimentLog : NSObject
@property(nonatomic, strong) NSLock* lock;
@property(nonatomic, strong) NSMutableString* storage;
@property(nonatomic, assign) BOOL truncated;
- (void)appendLine:(NSString*)line;
- (NSString*)snapshot;
@end

@implementation MOSAICBoundedExperimentLog
- (instancetype)init {
    self = [super init];
    if (self) {
        _lock = [[NSLock alloc] init];
        _storage = [NSMutableString string];
    }
    return self;
}
- (void)appendLine:(NSString*)line {
    if (line.length == 0) return;
    [self.lock lock];
    if (self.storage.length >= kMaximumLogUnits) {
        self.truncated = YES;
        [self.lock unlock];
        return;
    }
    NSUInteger remaining = kMaximumLogUnits - self.storage.length;
    NSString* bounded = line.length <= remaining ? line : [line substringToIndex:remaining];
    [self.storage appendString:bounded];
    if (self.storage.length < kMaximumLogUnits) [self.storage appendString:@"\n"];
    if (bounded.length != line.length) self.truncated = YES;
    [self.lock unlock];
}
- (NSString*)snapshot {
    [self.lock lock];
    NSString* result = [self.storage copy];
    [self.lock unlock];
    return result;
}
@end

@implementation MOSAICDeviceLabExperimentBridge

+ (void)runApplicationIdentifier:(NSString*)applicationIdentifier
                       arguments:(NSArray<NSString*>*)arguments
          maximumDurationSeconds:(NSUInteger)maximumDurationSeconds
                      completion:(MOSAICDeviceLabExperimentCompletion)completion {
    if (completion == nil) return;

    @synchronized(self) {
        if (gExperimentActive) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(ExperimentFailure(MOSAICL(@"device_lab.experiment.already_running"),
                    MOSAICL(@"device_lab.experiment.already_running_message")));
            });
            return;
        }
        gExperimentActive = YES;
    }

    NSString* argumentError = nil;
    if (!ValidateArguments(arguments ?: @[], &argumentError)) {
        @synchronized(self) { gExperimentActive = NO; }
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(ExperimentFailure(MOSAICL(@"device_lab.experiment.invalid_arguments"), argumentError));
        });
        return;
    }
    const NSUInteger duration = MAX(1, MIN(kMaximumRuntimeSeconds, maximumDurationSeconds));

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString* lookupError = nil;
        MOSAICLibraryEntry* entry = FindApplication(applicationIdentifier, &lookupError);
        if (entry == nil) {
            @synchronized(self) { gExperimentActive = NO; }
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(ExperimentFailure(MOSAICL(@"device_lab.experiment.application_not_found_title"), lookupError));
            });
            return;
        }
        NSURL* bundleURL = entry.bundleURL ?: [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
        if (bundleURL.path.length == 0) {
            @synchronized(self) { gExperimentActive = NO; }
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(ExperimentFailure(MOSAICL(@"device_lab.experiment.bundle_unavailable"),
                    MOSAICL(@"device_lab.experiment.bundle_unavailable_message")));
            });
            return;
        }

        MOSAICBoundedExperimentLog* log = [[MOSAICBoundedExperimentLog alloc] init];
        NSObject* finishLock = [[NSObject alloc] init];
        __block BOOL finished = NO;
        __block MOSAICGuestLaunchResult* initialResult = nil;

        void (^finish)(MOSAICGuestLaunchResult*, BOOL) =
        ^(MOSAICGuestLaunchResult* terminal, BOOL supervisionTimedOut) {
            @synchronized(finishLock) {
                if (finished) return;
                finished = YES;
            }
            @synchronized(self) { gExperimentActive = NO; }
            MOSAICGuestLaunchResult* chosen = terminal ?: initialResult;
            BOOL launchAccepted = initialResult != nil && (initialResult.remainsRunning || initialResult.ran);
            BOOL succeeded = !supervisionTimedOut && launchAccepted && chosen != nil &&
                (chosen.ran || initialResult.remainsRunning);
            NSString* title = chosen.title ?: (supervisionTimedOut ? MOSAICL(@"device_lab.experiment.supervision_timeout") : MOSAICL(@"device_lab.experiment.finished"));
            NSString* message = chosen.message ?: MOSAICL(@"diagnostics.no_details_available");
            if (supervisionTimedOut) {
                message = MOSAICL(@"device_lab.experiment.supervision_timeout_message");
            }
            NSDictionary* result = @{
                @"succeeded" : @(succeeded),
                @"title" : title,
                @"message" : message,
                @"duration" : @(chosen != nil ? chosen.duration : 0),
                @"runtimeLog" : [log snapshot],
                @"logTruncated" : @(log.truncated),
            };
            dispatch_async(dispatch_get_main_queue(), ^{ completion(result); });
        };

        initialResult = MOSAICLaunchGuest(
            bundleURL.path,
            arguments ?: @[],
            ^(NSString* line) { [log appendLine:line]; },
            ^(MOSAICGuestLaunchResult* terminal) { finish(terminal, NO); });

        @synchronized(finishLock) {
            if (finished) return;
        }
        if (initialResult == nil || !initialResult.remainsRunning) {
            finish(initialResult, NO);
            return;
        }

        NSString* inputKey = [initialResult.inputKey copy];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(duration * NSEC_PER_SEC)),
                       dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            @synchronized(finishLock) {
                if (finished) return;
            }
            if (inputKey.length == 0 ||
                !MOSAICRequestGuestTermination(inputKey, @"Device Lab experiment duration reached")) {
                [log appendLine:@"[DeviceLab] Impossibile inviare la richiesta di terminazione generation-bound."];
            } else {
                [log appendLine:@"[DeviceLab] Durata esperimento raggiunta; richiesta terminazione inviata."];
            }
        });

        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((duration + 45) * NSEC_PER_SEC)),
                       dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            @synchronized(finishLock) {
                if (finished) return;
            }
            finish(initialResult, YES);
        });
    });
}

@end

NS_ASSUME_NONNULL_END
