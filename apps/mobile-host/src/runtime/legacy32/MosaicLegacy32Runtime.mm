/*
 * Mosaic — Legacy32 mobile-host integration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicLegacy32Runtime.h"

#include <string>

#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32LegacyProfile.h>
#include <mosaic/process/ApplicationBundle.h>

namespace {

void SetError(NSError** error, NSInteger code, const mosaic::core::Status& status) {
    if (error == nullptr) return;
    NSString* message = status.message.empty()
        ? @"Il bundle non soddisfa il profilo Legacy32."
        : [NSString stringWithUTF8String:status.message.c_str()];
    *error = [NSError errorWithDomain:@"dev.mosaic.legacy32" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore Legacy32 sconosciuto."
    }];
}

NSString* ArchitectureLabel(mosaic::loader::Architecture architecture) {
    switch (architecture) {
        case mosaic::loader::Architecture::Armv7: return @"armv7";
        case mosaic::loader::Architecture::Armv7s: return @"armv7s";
        default: return nil;
    }
}

}  // namespace

BOOL MOSAICBundleUsesLegacyARM32(NSString* bundlePath,
                                 NSString* _Nullable * _Nullable architecture,
                                 NSError** error) {
    if (architecture != nullptr) *architecture = nil;
    if (bundlePath.length == 0) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.legacy32" code:1 userInfo:@{
                NSLocalizedDescriptionKey : @"Percorso bundle Legacy32 vuoto."
            }];
        }
        return NO;
    }

    mosaic::process::ApplicationInfo application;
    auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    if (!status) {
        SetError(error, 2, status);
        return NO;
    }
    if (!application.isNativeMobileApplication() || application.executablePath.empty()) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.legacy32" code:3 userInfo:@{
                NSLocalizedDescriptionKey : @"Legacy32 accetta soltanto bundle iOS/iPadOS con layout mobile."
            }];
        }
        return NO;
    }

    mosaic::loader::ImageInfo image;
    status = mosaic::loader::MachO32Inspector().inspectImage(application.executablePath, image);
    if (!status || !mosaic::loader::is32BitArchitecture(image.architecture)) {
        if (!status) SetError(error, 4, status);
        return NO;
    }
    status = mosaic::loader::MachO32LegacyProfile::validate(application.executablePath, image);
    if (!status) {
        SetError(error, 5, status);
        return NO;
    }

    NSString* label = ArchitectureLabel(image.architecture);
    if (label.length == 0) return NO;
    if (architecture != nullptr) *architecture = label;
    return YES;
}

NSString* MOSAICLegacy32ProviderName(void) {
    return @"Legacy iOS ARM32 (AOT)";
}
