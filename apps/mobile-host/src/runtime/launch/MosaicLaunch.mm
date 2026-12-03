/*
 * Mosaic — guest launch orchestration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: public launch entry point. Validation, signing/staging, isolated
 * runner supervision and the local development execution path live in focused
 * translation units behind MosaicLaunchInternal.h.
 * Changelog:
 * - 2026-08-30: enforce shared-backend SwiftUI bootstrap before AOT staging.
 */
#import "MosaicLaunch.h"

#import <TargetConditionals.h>

#import "MosaicLaunchInternal.h"
#import "MosaicLegacy32Runtime.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntime.h"
#import "MosaicLocalization.h"
#import "MosaicLibrary.h"
#import "MosaicSandboxPermissions.h"

#include <mosaic/compatibility/CompatibilityAnalyzer.h>
#include <mosaic/compatibility/ShimRegistry.h>
#include <mosaic/runtime/ApplicationRuntime.h>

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

bool ValidateSwiftUIBootstrap(NSString* bundlePath,
                              NSString** failureReason,
                              NSString** routeSummary) {
    const auto registry = mosaic::compatibility::ShimRegistry::makeDefault();
    mosaic::compatibility::CompatibilityAnalyzer analyzer(nullptr, registry);
    mosaic::compatibility::CompatibilityReport report;
    const auto status = analyzer.analyze(
        std::string(bundlePath.fileSystemRepresentation), report);
    if (!status) {
        if (failureReason != nullptr) {
            *failureReason = status.message.empty()
                ? @"Analisi compatibilità SwiftUI non riuscita."
                : [NSString stringWithUTF8String:status.message.c_str()];
        }
        return false;
    }
    if (!report.swiftRuntime.usesSwiftUI) return true;

    mosaic::runtime::ApplicationRuntime runtime;
    const auto plan = runtime.planSwiftUIBootstrap(report, registry);
    if (routeSummary != nullptr) {
        *routeSummary = [NSString stringWithFormat:
            @"SwiftUI: %s • Metal condiviso • WindowServer/Workspace • Input transport • lifecycle sessione",
            mosaic::runtime::swiftUIBootstrapDispositionName(plan.disposition)];
    }
    if (plan.ready) return true;

    NSMutableArray<NSString*>* blockers = [NSMutableArray arrayWithCapacity:plan.blockers.size()];
    for (const auto& blocker : plan.blockers) {
        NSString* value = [NSString stringWithUTF8String:blocker.c_str()];
        if (value.length > 0) [blockers addObject:value];
    }
    if (failureReason != nullptr) {
        *failureReason = blockers.count > 0
            ? [blockers componentsJoinedByString:@"; "]
            : @"Il percorso SwiftUI condiviso non è pronto.";
    }
    return false;
}
}

@implementation MOSAICGuestLaunchResult
@end

MOSAICGuestLaunchResult* MOSAICLaunchGuest(NSString* bundlePath,
                                           NSArray<NSString*>* arguments,
                                           void (^outputHandler)(NSString* line),
                                           MOSAICGuestTerminationHandler terminationHandler) {
    return MOSAICLaunchGuestWithOptions(bundlePath, arguments, nil, outputHandler, terminationHandler);
}

MOSAICGuestLaunchResult* MOSAICLaunchGuestWithOptions(NSString* bundlePath,
                                                      NSArray<NSString*>* arguments,
                                                      NSDictionary<NSString*, id>* launchOptions,
                                                      void (^outputHandler)(NSString* line),
                                                      MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    NSDate* startedAt = [NSDate date];

    NSError* error = nil;
    NSArray<NSString*>* validatedArguments = MOSAICValidateGuestArguments(arguments, &error);
    if (validatedArguments == nil) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.invalid_guest_arguments");
        result.message = error.localizedDescription ?: @"The argv list is invalid.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSString* swiftUIFailure = nil;
    NSString* swiftUIRoute = nil;
    if (!ValidateSwiftUIBootstrap(bundlePath, &swiftUIFailure, &swiftUIRoute)) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.swiftui_bootstrap_unavailable");
        result.message = swiftUIFailure ?: @"The guest requires an unverified SwiftUI path.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        if (outputHandler != nil) {
            outputHandler([NSString stringWithFormat:@"[MosaicSwiftUI] avvio bloccato: %@",
                result.message]);
        }
        return result;
    }
    if (swiftUIRoute.length > 0 && outputHandler != nil) outputHandler(swiftUIRoute);

    const BOOL nativeMobileGuest = IsNativeMobileGuest(bundlePath);
    NSString* legacyArchitecture = nil;
#if MOSAIC_BUILD_LEGACY32
    const BOOL legacy32Guest = nativeMobileGuest &&
        MOSAICBundleUsesLegacyARM32(bundlePath, &legacyArchitecture, nil);
#else
    const BOOL legacy32Guest = NO;
#endif
    NSString* architecture = legacy32Guest
        ? legacyArchitecture
        : MOSAICDetectArchitecture(bundlePath);

    if (nativeMobileGuest && !legacy32Guest && !MOSAICArchitectureIsSupported(architecture)) {
        result.ran = NO;
        result.title = @"Architettura iOS/iPadOS non supportata";
        result.message = architecture.length > 0
            ? [NSString stringWithFormat:
                @"Il bundle usa %@; il percorso nativo richiede ARM64/ARM64e.", architecture]
            : @"Non è stato possibile determinare un'architettura ARM64 eseguibile per il bundle.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    if (nativeMobileGuest) {
        NSString* minimumVersion = nil;
        if (!MOSAICSystemMeetsBundleMinimumVersion(bundlePath, &minimumVersion)) {
            NSOperatingSystemVersion host = NSProcessInfo.processInfo.operatingSystemVersion;
            result.ran = NO;
            result.title = @"Versione iOS/iPadOS non compatibile";
            result.message = [NSString stringWithFormat:
                @"Questa app richiede iOS/iPadOS %@ o successivo. Il runtime host è %ld.%ld.%ld.",
                minimumVersion ?: @"più recente",
                (long)host.majorVersion,
                (long)host.minorVersion,
                (long)host.patchVersion];
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            return result;
        }
    }

    if (legacy32Guest) {
        if (outputHandler != nil) {
            outputHandler([NSString stringWithFormat:
                @"Guest iOS Legacy %@: selezionato provider ARM32 full-AOT.",
                legacyArchitecture ?: @"armv7"]);
        }
    } else if (MOSAICArchitectureIsSupported(architecture)) {
        if (nativeMobileGuest) {
            if (outputHandler != nil) {
                outputHandler(@"Guest iOS/iPadOS ARM64: preflight superato; preparazione runtime condivisa…");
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
        result.title = MOSAICL(@"runtime.launch.isolated_runner_unavailable");
        result.message = error.localizedDescription ?: @"No sanitized runner slot is available.";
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

    NSMutableDictionary<NSString*, id>* trustedOptions =
        launchOptions != nil ? [launchOptions mutableCopy] : [NSMutableDictionary dictionary];
    // Security identity is derived from the Library, never accepted from caller-supplied
    // launch options. ARM32 and ARM64 share the same capability-root policy.
    [trustedOptions removeObjectForKey:@"sandboxEntryID"];
    MOSAICLibraryEntry* libraryEntry =
        [MOSAICLibraryManager.sharedManager entryForBundlePath:bundlePath];
    if (libraryEntry.entryID.length > 0) trustedOptions[@"sandboxEntryID"] = libraryEntry.entryID;

#if MOSAIC_BUILD_LEGACY32
    if (legacy32Guest) {
        MOSAICLegacy32PreparedArtifact* legacyArtifact = MOSAICPrepareLegacy32Artifact(
            bundlePath,
            lease.appGroupIdentifier,
            lease.extensionIdentifier,
            outputHandler,
            &error);
        if (legacyArtifact == nil) {
            result.ran = NO;
            result.title = @"Preparazione AOT32 fallita";
            result.message = error.localizedDescription ?: @"Il backend ARM32 non ha prodotto un artifact valido.";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            MOSAICRecycleRunnerLease(lease, outputHandler);
            return result;
        }

        MOSAICPreparedGuestBundle* preparedBundle = MOSAICPrepareLegacy32RunnerBundle(
            bundlePath,
            legacyArtifact,
            lease.appGroupIdentifier,
            outputHandler,
            &error);
        if (preparedBundle == nil) {
            result.ran = NO;
            result.title = @"Staging Legacy32 fallito";
            result.message = error.localizedDescription ?: @"Impossibile stageare artifact e carrier nella runner slot.";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            MOSAICRecycleRunnerLease(lease, outputHandler);
            return result;
        }

        return MOSAICLaunchPreparedGuestInRunner(
            preparedBundle,
            lease,
            validatedArguments,
            trustedOptions,
            startedAt,
            outputHandler,
            terminationHandler);
    }
#endif

    NSString* cacheTag = [NSString stringWithFormat:@"slot%lu", (unsigned long)lease.slotIndex];
    NSString* dylibPath = MOSAICPrepareSignedGuestDylib(
        bundlePath, lease.extensionIdentifier, cacheTag, &error);
    if (dylibPath.length == 0) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_preparation_failed");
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
        result.title = MOSAICL(@"runtime.launch.guest_bundle_preparation_failed");
        result.message = error.localizedDescription ?: @"Unknown Error";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        MOSAICRecycleRunnerLease(lease, outputHandler);
        return result;
    }

    return MOSAICLaunchPreparedGuestInRunner(
        preparedBundle,
        lease,
        validatedArguments,
        trustedOptions,
        startedAt,
        outputHandler,
        terminationHandler);
#else
    if (legacy32Guest) {
        result.ran = NO;
        result.title = @"Legacy32 richiede la runner iOS/iPadOS";
        result.message = @"La preparazione ARM32 è disponibile, ma l'esecuzione Legacy32 è confinata alle runner slot mobile generation-bound.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSString* dylibPath = MOSAICPrepareSignedGuestDylib(
        bundlePath, kLegacyRunnerExtensionIdentifier, nil, &error);
    if (dylibPath.length == 0) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_preparation_failed");
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    return MOSAICLaunchSignedGuestLocally(
        bundlePath, dylibPath, validatedArguments, startedAt, outputHandler);
#endif
}
