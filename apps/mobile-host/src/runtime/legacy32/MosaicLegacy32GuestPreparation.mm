/*
 * Mosaic — Legacy32 generation-bound runner staging.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 integration. The ARM32 application is staged only as
 * guest data; the signed AArch64 carrier is the sole host-executable payload.
 */
#import "MosaicLaunchInternal.h"
#import "MosaicLegacy32Runtime.h"

#include <filesystem>
#include <string>

#include <mosaic/process/ApplicationBundle.h>

namespace {

static NSString* const kLegacy32RuntimeDirectory = @".MosaicRuntime";
static NSString* const kLegacy32ArtifactName = @"guest.mo32";
static NSString* const kLegacy32CarrierName = @"guest-aot32.dylib";
static NSString* const kLegacy32MetadataName = @"legacy32.plist";
static NSString* const kLegacy32ReadyVersion = @"legacy32-runner-bundle-v1";

void SetError(NSError** error, NSInteger code, NSString* message) {
    if (error == nullptr) return;
    *error = [NSError errorWithDomain:@"dev.mosaic.legacy32.staging" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore staging Legacy32 sconosciuto."
    }];
}

NSString* SafeComponent(NSString* value) {
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSArray<NSString*>* pieces = [value componentsSeparatedByCharactersInSet:allowed.invertedSet];
    NSString* safe = [pieces componentsJoinedByString:@"_"];
    return safe.length > 0 ? safe : @"legacy32";
}

BOOL InspectExecutableRelativePath(NSString* bundlePath,
                                   NSString** executableRelative,
                                   NSString** bundleIdentifier,
                                   NSError** error) {
    mosaic::process::ApplicationInfo application;
    const auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    if (!status || !application.isNativeMobileApplication()) {
        NSString* detail = status.message.empty()
            ? @"Il bundle non usa il layout iOS/iPadOS previsto."
            : [NSString stringWithUTF8String:status.message.c_str()];
        SetError(error, 1, detail);
        return NO;
    }

    std::error_code relativeError;
    const std::filesystem::path relative = std::filesystem::relative(
        std::filesystem::path(application.executablePath),
        std::filesystem::path(application.bundlePath), relativeError);
    if (relativeError || relative.empty() || relative.is_absolute()) {
        SetError(error, 2, @"L'eseguibile ARM32 non risolve nel bundle applicazione.");
        return NO;
    }
    for (const auto& part : relative) {
        if (part == "..") {
            SetError(error, 2, @"L'eseguibile ARM32 risolve fuori dal bundle applicazione.");
            return NO;
        }
    }

    if (executableRelative != nullptr) {
        *executableRelative = [NSString stringWithUTF8String:relative.generic_string().c_str()];
    }
    if (bundleIdentifier != nullptr) {
        NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
            [bundlePath stringByAppendingPathComponent:@"Info.plist"]] ?: @{};
        *bundleIdentifier = info[@"CFBundleIdentifier"];
    }
    return YES;
}

BOOL CopyRegularFile(NSURL* source, NSURL* destination, NSNumber* permissions,
                     NSError** error) {
    NSFileManager* manager = NSFileManager.defaultManager;
    [manager removeItemAtURL:destination error:nil];
    if (![manager copyItemAtURL:source toURL:destination error:error]) return NO;
    if (permissions != nil) {
        [manager setAttributes:@{NSFilePosixPermissions : permissions}
                  ofItemAtPath:destination.path error:nil];
    }
    return YES;
}

}  // namespace

MOSAICPreparedGuestBundle* MOSAICPrepareLegacy32RunnerBundle(
    NSString* bundlePath,
    MOSAICLegacy32PreparedArtifact* artifact,
    NSString* appGroupIdentifier,
    void (^outputHandler)(NSString* line),
    NSError** error) {
    if (bundlePath.length == 0 || artifact == nil || artifact.cacheKey.length == 0 ||
        artifact.artifactURL == nil || artifact.carrierURL == nil) {
        SetError(error, 3, @"Artifact Legacy32 incompleto durante lo staging della runner.");
        return nil;
    }

    NSString* originalExecutableRelative = nil;
    NSString* bundleIdentifier = nil;
    if (!InspectExecutableRelativePath(bundlePath, &originalExecutableRelative,
                                       &bundleIdentifier, error)) {
        return nil;
    }

    NSFileManager* manager = NSFileManager.defaultManager;
    NSURL* groupURL = [manager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) {
        SetError(error, 4, @"Il contenitore della runner slot Legacy32 non è accessibile.");
        return nil;
    }
    if (![manager fileExistsAtPath:artifact.artifactURL.path] ||
        ![manager fileExistsAtPath:artifact.carrierURL.path]) {
        SetError(error, 5, @"Artifact o carrier Legacy32 non è più presente nella cache di preparazione.");
        return nil;
    }

    NSString* cacheKey = SafeComponent(
        [NSString stringWithFormat:@"legacy32-%@", artifact.cacheKey]);
    NSURL* bundlesRoot = [groupURL URLByAppendingPathComponent:@"MosaicRunner/bundles"
                                                    isDirectory:YES];
    NSURL* cacheRoot = [bundlesRoot URLByAppendingPathComponent:cacheKey isDirectory:YES];
    NSURL* finalBundle = [cacheRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    NSURL* readyURL = [cacheRoot URLByAppendingPathComponent:@"ready.version"];
    NSString* expectedReady = [NSString stringWithFormat:@"%@|%@",
        kLegacy32ReadyVersion, artifact.cacheKey];
    NSString* existingReady = [NSString stringWithContentsOfURL:readyURL
        encoding:NSUTF8StringEncoding error:nil];
    NSString* carrierRelative = [kLegacy32RuntimeDirectory
        stringByAppendingPathComponent:kLegacy32CarrierName];
    NSURL* finalCarrier = [finalBundle URLByAppendingPathComponent:carrierRelative];
    NSURL* finalArtifact = [[finalBundle URLByAppendingPathComponent:kLegacy32RuntimeDirectory
                                                        isDirectory:YES]
        URLByAppendingPathComponent:kLegacy32ArtifactName];
    if ([existingReady isEqualToString:expectedReady] &&
        [manager fileExistsAtPath:finalCarrier.path] &&
        [manager fileExistsAtPath:finalArtifact.path]) {
        MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
        prepared.bundleURL = finalBundle;
        prepared.cacheKey = cacheKey;
        prepared.executableRelativePath = carrierRelative;
        prepared.guestKind = @"legacy32";
        prepared.bundleIdentifier = bundleIdentifier;
        prepared.startupGracePeriod = 1.0;
        return prepared;
    }

    if (![manager createDirectoryAtURL:bundlesRoot withIntermediateDirectories:YES
                            attributes:nil error:error]) {
        return nil;
    }
    NSURL* temporaryRoot = [bundlesRoot URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", cacheKey, NSUUID.UUID.UUIDString]
                                                   isDirectory:YES];
    NSURL* temporaryBundle = [temporaryRoot URLByAppendingPathComponent:@"Guest.app"
                                                            isDirectory:YES];
    [manager removeItemAtURL:temporaryRoot error:nil];
    if (![manager createDirectoryAtURL:temporaryRoot withIntermediateDirectories:YES
                             attributes:nil error:error] ||
        ![manager copyItemAtURL:[NSURL fileURLWithPath:bundlePath]
                          toURL:temporaryBundle error:error]) {
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    // Never propagate source-side runtime caches into the guest-visible bundle.
    NSURL* runtimeDirectory = [temporaryBundle
        URLByAppendingPathComponent:kLegacy32RuntimeDirectory isDirectory:YES];
    [manager removeItemAtURL:runtimeDirectory error:nil];
    if (![manager createDirectoryAtURL:runtimeDirectory withIntermediateDirectories:YES
                             attributes:nil error:error]) {
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    NSURL* stagedArtifact = [runtimeDirectory URLByAppendingPathComponent:kLegacy32ArtifactName];
    NSURL* stagedCarrier = [runtimeDirectory URLByAppendingPathComponent:kLegacy32CarrierName];
    NSDictionary* carrierAttributes = [manager attributesOfItemAtPath:artifact.carrierURL.path
                                                                 error:nil];
    if (!CopyRegularFile(artifact.artifactURL, stagedArtifact, @0644, error) ||
        !CopyRegularFile(artifact.carrierURL, stagedCarrier,
                         carrierAttributes[NSFilePosixPermissions] ?: @0755, error)) {
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    NSDictionary* metadata = @{
        @"format" : @1,
        @"guestKind" : @"legacy32",
        @"architecture" : artifact.architecture ?: @"armv7",
        @"mainGuestPath" : artifact.mainGuestPath ?: @"",
        @"originalExecutableRelativePath" : originalExecutableRelative ?: @"",
        @"artifactRelativePath" : [kLegacy32RuntimeDirectory
            stringByAppendingPathComponent:kLegacy32ArtifactName],
        @"carrierRelativePath" : carrierRelative,
        @"cacheKey" : artifact.cacheKey,
    };
    NSURL* metadataURL = [runtimeDirectory URLByAppendingPathComponent:kLegacy32MetadataName];
    if (![metadata writeToURL:metadataURL atomically:YES]) {
        SetError(error, 6, @"Impossibile scrivere il manifest di staging Legacy32.");
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    NSURL* temporaryReady = [temporaryRoot URLByAppendingPathComponent:@"ready.version"];
    if (![expectedReady writeToURL:temporaryReady atomically:YES
                          encoding:NSUTF8StringEncoding error:error]) {
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    [manager removeItemAtURL:cacheRoot error:nil];
    if (![manager moveItemAtURL:temporaryRoot toURL:cacheRoot error:error]) {
        [manager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"Legacy32 runner bundle pronto: ARM32 guest=data, %lu blocchi AOT, carrier ARM64 firmato.",
            (unsigned long)artifact.blockCount]);
    }

    MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
    prepared.bundleURL = finalBundle;
    prepared.cacheKey = cacheKey;
    prepared.executableRelativePath = carrierRelative;
    prepared.guestKind = @"legacy32";
    prepared.bundleIdentifier = bundleIdentifier;
    prepared.startupGracePeriod = 1.0;
    return prepared;
}
