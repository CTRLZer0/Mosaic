/*
 * Mosaic — guest launch orchestration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: public launch entry point. Validation, signing/staging, isolated
 * runner supervision and the local development execution path live in focused
 * translation units behind MosaicLaunchInternal.h.
 */
#import "MosaicLaunch.h"

#import <TargetConditionals.h>

#import "MosaicLaunchInternal.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntime.h"

#if MOSAIC_BUILD_DBT_ENABLED
#include <mosaic/dbt/TranslatedAOTPreparation.h>
#endif

namespace {
static NSString* const kLegacyRunnerExtensionIdentifier = @"dev.mosaic.Mobile.MosaicAOT";

bool IsExperimentalTranslatedArchitecture(NSString* architecture) {
#if MOSAIC_BUILD_DBT_ENABLED
    return [architecture isEqualToString:@"x86-64"];
#else
    (void)architecture;
    return false;
#endif
}

BOOL PrepareAOTBeforeLaunch(NSString* bundlePath,
                            NSString* architecture,
                            void (^outputHandler)(NSString* line),
                            NSError** error) {
    if (MOSAICArchitectureIsSupported(architecture)) {
        if (outputHandler != nil) outputHandler(@"Preparazione AOT automatica…");
        return MOSAICBuildAOTImage(bundlePath, error);
    }

#if MOSAIC_BUILD_DBT_ENABLED
    if ([architecture isEqualToString:@"x86-64"]) {
        if (outputHandler != nil) {
            outputHandler(@"Preparazione AOT x86-64 automatica…");
        }
        mosaic::dbt::TranslatedAOTPreparationResult preparation;
        const auto status = mosaic::dbt::TranslatedAOTPreparationService().ensureForBundle(
            std::string(bundlePath.fileSystemRepresentation), preparation);
        if (status) return YES;
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.aot" code:2 userInfo:@{
                NSLocalizedDescriptionKey :
                    [NSString stringWithUTF8String:status.message.c_str()]
            }];
        }
        return NO;
    }
#endif

    return YES;
}

NSString* PrepareSignedMainImage(NSString* bundlePath,
                                 NSString* architecture,
                                 NSString* signingIdentifier,
                                 NSString* cacheTag,
                                 NSError** error) {
#if MOSAIC_BUILD_DBT_ENABLED
    if ([architecture isEqualToString:@"x86-64"]) {
        return MOSAICPrepareSignedTranslatedGuestDylib(
            bundlePath, signingIdentifier, cacheTag, error);
    }
#endif
    return MOSAICPrepareSignedGuestDylib(
        bundlePath, signingIdentifier, cacheTag, error);
}
}  // namespace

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

    NSString* architecture = MOSAICDetectArchitecture(bundlePath);
    const bool translatedArchitecture = IsExperimentalTranslatedArchitecture(architecture);
    if (MOSAICArchitectureIsSupported(architecture) || translatedArchitecture) {
        NSError* aotError = nil;
        if (!PrepareAOTBeforeLaunch(bundlePath, architecture, outputHandler, &aotError)) {
            result.ran = NO;
            result.title = @"Preparazione AOT fallita";
            result.message = aotError.localizedDescription ?: @"Errore sconosciuto";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            return result;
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
    NSString* dylibPath = PrepareSignedMainImage(
        bundlePath, architecture, lease.extensionIdentifier, cacheTag, &error);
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
    NSString* dylibPath = PrepareSignedMainImage(
        bundlePath, architecture, kLegacyRunnerExtensionIdentifier, nil, &error);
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
