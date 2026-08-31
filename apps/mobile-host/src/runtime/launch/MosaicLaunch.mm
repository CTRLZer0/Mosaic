/*
 * Mosaic — guest launch orchestration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: public launch entry point. Validation, signing/staging, isolated
 * runner supervision and the local development execution path live in focused
 * translation units behind MosaicLaunchInternal.h.
 * Changelog:
 * - 2026-08-31: use shared ApplicationBundle platform metadata for native mobile routing.
 * - 2026-08-31: route native iOS/iPadOS apps through the existing slot pipeline without AOT generation.
 */
#import "MosaicLaunch.h"

#import <TargetConditionals.h>

#import "MosaicLaunchInternal.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntime.h"

#include <string>
#include <mosaic/process/ApplicationBundle.h>

namespace {
static NSString* const kLegacyRunnerExtensionIdentifier = @"dev.mosaic.Mobile.MosaicAOT";

static BOOL IsNativeMobileGuest(NSString* bundlePath) {
    if (bundlePath.length == 0) return NO;
    mosaic::process::ApplicationInfo application;
    const auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    return status && application.isNativeMobileApplication();
}
}

@implementation MOSAICGuestLaunchResult
@end

MOSAICGuestLaunchResult* MOSAICLaunchGuest(NSString* bundlePath,
                                           NSArray<NSString*>* arguments,
                                           void (^outputHandler)(NSString* line),
                                           MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    NSDate* startedAt = [NSDate date];

    NSError* error = nil;
    NSArray<NSString*>* validatedArguments = MOSAICValidateGuestArguments(arguments, &error);
    if (validatedArguments == nil) {
        result.ran = NO;
        result.title = @"Argomenti guest non validi";
        result.message = error.localizedDescription ?: @"La lista argv non è valida.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    const BOOL nativeMobileGuest = IsNativeMobileGuest(bundlePath);
    NSString* architecture = MOSAICDetectArchitecture(bundlePath);
    if (MOSAICArchitectureIsSupported(architecture)) {
        if (nativeMobileGuest) {
            if (outputHandler != nil) {
                outputHandler(@"Guest iOS/iPadOS ARM64: preparazione nativa nella runner slot…");
            }
        } else {
            if (outputHandler != nil) outputHandler(@"Preparazione AOT automatica…");
            NSError* aotError = nil;
            if (!MOSAICBuildAOTImage(bundlePath, &aotError) && outputHandler != nil) {
                outputHandler([NSString stringWithFormat:
                    @"AOT non disponibile, continuo con il percorso firmato: %@",
                    aotError.localizedDescription ?: @"errore sconosciuto"]);
            }
        }
    }

#if TARGET_OS_IOS
    MOSAICRunnerSlotCoordinator* coordinator = MOSAICRunnerSlotCoordinator.sharedCoordinator;
    MOSAICRunnerLease* lease = [coordinator acquireLeaseForAppKey:MOSAICGuestLeaseAppKey(bundlePath)
                                                            error:&error];
    if (lease == nil) {
        result.ran = NO;
        result.title = @"Runner isolato non disponibile";
        result.message = error.localizedDescription ?: @"Nessuna runner slot sanitizzata disponibile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"Runner Slot%lu generation %llu acquisito (%@).",
            (unsigned long)lease.slotIndex,
            (unsigned long long)lease.generation,
            lease.extensionIdentifier]);
    }

    NSString* cacheTag = [NSString stringWithFormat:@"slot%lu", (unsigned long)lease.slotIndex];
    NSString* dylibPath = MOSAICPrepareSignedGuestDylib(
        bundlePath, lease.extensionIdentifier, cacheTag, &error);
    if (dylibPath.length == 0) {
        result.ran = NO;
        result.title = @"Preparazione guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    MOSAICPreparedGuestBundle* preparedBundle = MOSAICPrepareSharedGuestBundle(
        bundlePath,
        dylibPath,
        lease.appGroupIdentifier,
        lease.extensionIdentifier,
        outputHandler,
        &error);
    if (preparedBundle == nil) {
        result.ran = NO;
        result.title = @"Preparazione bundle guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    return MOSAICLaunchPreparedGuestInRunner(
        preparedBundle,
        lease,
        validatedArguments,
        startedAt,
        outputHandler,
        terminationHandler);
#else
    NSString* dylibPath = MOSAICPrepareSignedGuestDylib(
        bundlePath, kLegacyRunnerExtensionIdentifier, nil, &error);
    if (dylibPath.length == 0) {
        result.ran = NO;
        result.title = @"Preparazione guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    return MOSAICLaunchSignedGuestLocally(
        bundlePath, dylibPath, validatedArguments, startedAt, outputHandler);
#endif
}
