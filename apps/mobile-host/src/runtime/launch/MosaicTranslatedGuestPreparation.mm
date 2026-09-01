/*
 * Mosaic — translated guest preparation for the mobile dyld path.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes dependency-graph AOT preparation, the existing signing
 * identity and signed-image cache into one mobile preparation step. Execution
 * remains owned by the runner-side translated runtime.
 */
#import "MosaicLaunchInternal.h"

#import "MosaicCertificate.h"
#import "MosaicSignedImageCache.h"
#import "MosaicSigner.h"

#include <string>

#include <mosaic/dbt/TranslatedAOTGraphPreparation.h>

namespace {

static NSString* const kTranslatedCarrierCacheVersion = @"2";

NSError* TranslatedPreparationError(NSInteger code, const mosaic::core::Status& status) {
    NSString* message = status.message.empty()
        ? @"Preparazione del carrier tradotto fallita."
        : [NSString stringWithUTF8String:status.message.c_str()];
    return [NSError errorWithDomain:@"dev.mosaic.translated-preparation" code:code userInfo:@{
        NSLocalizedDescriptionKey : message
    }];
}

BOOL SafeCacheTag(NSString* value) {
    if (value.length == 0) return YES;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    return [value rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

NSString* TranslatedCarrierPath(NSString* bundlePath, NSString* cacheTag) {
    NSString* fileName = cacheTag.length == 0
        ? @"main.dylib"
        : [NSString stringWithFormat:@"main.%@.dylib", cacheTag];
    return [[bundlePath stringByAppendingPathComponent:
        @"Contents/Resources/Mosaic/Translations/x86_64-darwin"]
        stringByAppendingPathComponent:fileName];
}

}  // namespace

NSString* MOSAICPrepareSignedTranslatedGuestDylib(
    NSString* bundlePath,
    NSString* signingIdentifier,
    NSString* cacheTag,
    NSError** error) {
    if (bundlePath.length == 0 || signingIdentifier.length == 0 || !SafeCacheTag(cacheTag)) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.translated-preparation" code:1 userInfo:@{
                NSLocalizedDescriptionKey : @"Parametri del carrier tradotto non validi."
            }];
        }
        return nil;
    }

    mosaic::dbt::TranslatedAOTGraphPreparationResult preparation;
    auto status = mosaic::dbt::TranslatedAOTGraphPreparationService().ensureForBundle(
        std::string(bundlePath.fileSystemRepresentation), preparation);
    if (!status) {
        if (error != nullptr) *error = TranslatedPreparationError(2, status);
        return nil;
    }

    NSString* artifactPath = [NSString stringWithUTF8String:preparation.carrierPath.c_str()];
    NSString* carrierPath = TranslatedCarrierPath(bundlePath, cacheTag);
    NSString* versionPath = [carrierPath stringByAppendingString:@".version"];
    NSString* expectedVersion = [NSString stringWithFormat:@"translated-graph-carrier-%@|%@",
                                  kTranslatedCarrierCacheVersion, signingIdentifier];
    if (MOSAICSignedImageCacheIsCurrent(
            carrierPath, versionPath, expectedVersion, @[artifactPath])) {
        return carrierPath;
    }

    NSError* innerError = nil;
    NSData* unsignedCarrier = [NSData dataWithContentsOfFile:artifactPath
                                                    options:NSDataReadingMappedIfSafe
                                                      error:&innerError];
    if (unsignedCarrier.length == 0) {
        if (error != nullptr) {
            *error = innerError ?: [NSError errorWithDomain:@"dev.mosaic.translated-preparation"
                                                       code:3 userInfo:@{
                NSLocalizedDescriptionKey : @"Carrier AOT graph non leggibile."
            }];
        }
        return nil;
    }

    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&innerError);
    if (identity == nil) {
        if (error != nullptr) *error = innerError;
        return nil;
    }

    // The merged graph carrier is one native runtime dylib. All translated
    // code was produced before this point; signing only makes its immutable
    // __TEXT acceptable to AMFI/dyld and never introduces RWX/JIT memory.
    NSData* signedCarrier = MOSAICSignNativeMachO(
        unsignedCarrier, identity, signingIdentifier, &innerError);
    if (signedCarrier == nil) {
        if (error != nullptr) *error = innerError;
        return nil;
    }

    if (!MOSAICPublishSignedImageCache(signedCarrier, carrierPath, versionPath,
                                       expectedVersion, &innerError)) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    return carrierPath;
}
