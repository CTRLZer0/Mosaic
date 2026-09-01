/*
 * Mosaic — translated guest preparation for the mobile dyld path.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the generic translated-AOT compiler, native Mach-O carrier,
 * existing signing identity and signed-image cache into one mobile preparation
 * step. Execution remains owned by the runner-side translated runtime.
 */
#import "MosaicLaunchInternal.h"

#import "MosaicCertificate.h"
#import "MosaicSignedImageCache.h"
#import "MosaicSigner.h"

#include <string>

#include <mosaic/dbt/TranslatedAOTMapping.h>
#include <mosaic/dbt/TranslatedAOTPreparation.h>
#include <mosaic/dbt/TranslatedMachOCarrier.h>

namespace {

static NSString* const kTranslatedCarrierCacheVersion = @"1";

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

    mosaic::dbt::TranslatedAOTPreparationResult preparation;
    auto status = mosaic::dbt::TranslatedAOTPreparationService().ensureForBundle(
        std::string(bundlePath.fileSystemRepresentation), preparation);
    if (!status) {
        if (error != nullptr) *error = TranslatedPreparationError(2, status);
        return nil;
    }

    NSString* artifactPath = [NSString stringWithUTF8String:preparation.imagePath.c_str()];
    NSString* carrierPath = TranslatedCarrierPath(bundlePath, cacheTag);
    NSString* versionPath = [carrierPath stringByAppendingString:@".version"];
    NSString* expectedVersion = [NSString stringWithFormat:@"translated-carrier-%@|%@",
                                  kTranslatedCarrierCacheVersion, signingIdentifier];
    if (MOSAICSignedImageCacheIsCurrent(
            carrierPath, versionPath, expectedVersion, @[artifactPath])) {
        return carrierPath;
    }

    mosaic::dbt::TranslatedAOTMapping artifact;
    status = artifact.open(preparation.imagePath);
    if (!status) {
        if (error != nullptr) *error = TranslatedPreparationError(3, status);
        return nil;
    }

    mosaic::dbt::TranslatedMachOCarrierResult carrier;
    status = mosaic::dbt::TranslatedMachOCarrierBuilder().build(
        artifact.description(), artifact.code(), artifact.guestPayload(), {}, carrier);
    if (!status) {
        if (error != nullptr) *error = TranslatedPreparationError(4, status);
        return nil;
    }

    NSData* unsignedCarrier = [NSData dataWithBytes:carrier.image.bytes.data()
                                             length:carrier.image.bytes.size()];
    NSError* innerError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&innerError);
    if (identity == nil) {
        if (error != nullptr) *error = innerError;
        return nil;
    }

    // The translated carrier is a native runtime dylib, not a guest executable.
    // Reuse the native signer so AMFI sees normal dylib entitlements and dyld
    // can map __TEXT executable without any RWX/JIT transition.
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
