/*
 * Mosaic — guest launch validation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: argv bounds and stable application identity used by runner leasing.
 */
#import "MosaicLaunchInternal.h"

#include <cstring>

namespace {
constexpr NSUInteger kMaxGuestArgumentCount = 256;
constexpr NSUInteger kMaxGuestArgumentLength = 16 * 1024;
constexpr NSUInteger kMaxGuestArgumentBytes = 128 * 1024;
}

NSArray<NSString*>* MOSAICValidateGuestArguments(NSArray<NSString*>* arguments,
                                                  NSError** error) {
    NSArray* supplied = arguments ?: @[];
    if (![supplied isKindOfClass:NSArray.class] || supplied.count > kMaxGuestArgumentCount) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                NSLocalizedDescriptionKey : @"Lista argomenti guest non valida o troppo lunga."
            }];
        }
        return nil;
    }

    NSMutableArray<NSString*>* validated = [NSMutableArray arrayWithCapacity:supplied.count];
    NSUInteger totalBytes = 0;
    for (id value in supplied) {
        if (![value isKindOfClass:NSString.class]) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                    NSLocalizedDescriptionKey : @"Gli argomenti guest devono essere stringhe."
                }];
            }
            return nil;
        }

        NSString* argument = (NSString*)value;
        NSData* utf8 = [argument dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
        if (utf8 == nil || utf8.length > kMaxGuestArgumentLength ||
            (utf8.length > 0 && std::memchr(utf8.bytes, 0, utf8.length) != nullptr) ||
            totalBytes > kMaxGuestArgumentBytes - MIN(utf8.length, kMaxGuestArgumentBytes)) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                    NSLocalizedDescriptionKey : @"Un argomento guest è invalido o supera i limiti di trasporto."
                }];
            }
            return nil;
        }

        totalBytes += utf8.length;
        if (totalBytes > kMaxGuestArgumentBytes) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                    NSLocalizedDescriptionKey : @"Gli argomenti guest superano il limite complessivo di trasporto."
                }];
            }
            return nil;
        }
        [validated addObject:argument];
    }
    return [validated copy];
}

NSString* MOSAICGuestLeaseAppKey(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]] ?: @{};
    NSString* identifier = info[@"CFBundleIdentifier"];
    return identifier.length > 0 ? identifier : bundlePath.stringByStandardizingPath;
}
