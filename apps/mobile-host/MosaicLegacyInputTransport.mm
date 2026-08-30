/*
 * Mosaic — legacy guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded JSONL compatibility writer used only when the mmap input
 * plane is unavailable. Generation-bound fast input lives in MosaicInputTransport.
 */
#import "MosaicLaunchInternal.h"

#import <fcntl.h>
#import <unistd.h>

namespace {
static NSString* const kRunnerInputDirectory = @"MosaicRunner/input";
static NSString* const kLegacyRunnerAppGroup = @"group.dev.mosaic.shared";
static NSObject* MosaicInputWriteLock;
static uint64_t MosaicInputSequence = 0;

static NSString* MosaicSafeInputKey(NSString* inputKey) {
    if (inputKey.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString stringWithCapacity:inputKey.length];
    for (NSUInteger index = 0; index < inputKey.length; ++index) {
        unichar character = [inputKey characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safe appendFormat:@"%C", character];
    }
    return safe.length == inputKey.length ? safe : nil;
}
}

BOOL MOSAICSendGuestInputEventLegacy(NSString* inputKey,
                                     NSDictionary<NSString*, id>* event) {
#if TARGET_OS_IOS
    NSString* safeKey = MosaicSafeInputKey(inputKey);
    if (safeKey.length == 0 || ![event isKindOfClass:NSDictionary.class]) return NO;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:kLegacyRunnerAppGroup];
    if (groupURL == nil) return NO;
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:kRunnerInputDirectory
                                                    isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directoryURL
                                withIntermediateDirectories:YES
                                                 attributes:nil error:nil]) return NO;

    NSMutableDictionary* payload = [event mutableCopy];
    static dispatch_once_t lockOnce;
    dispatch_once(&lockOnce, ^{ MosaicInputWriteLock = [[NSObject alloc] init]; });
    @synchronized(MosaicInputWriteLock) { payload[@"seq"] = @(++MosaicInputSequence); }

    NSData* data = [NSJSONSerialization dataWithJSONObject:payload options:0 error:nil];
    if (data == nil) return NO;
    NSMutableData* line = [data mutableCopy];
    const uint8_t newline = '\n';
    [line appendBytes:&newline length:1];

    NSURL* inputURL = [directoryURL URLByAppendingPathComponent:
        [safeKey stringByAppendingPathExtension:@"jsonl"]];
    int fd = open(inputURL.fileSystemRepresentation, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return NO;

    ssize_t written = 0;
    @synchronized(MosaicInputWriteLock) {
        const uint8_t* bytes = static_cast<const uint8_t*>(line.bytes);
        const ssize_t length = static_cast<ssize_t>(line.length);
        while (written < length) {
            const ssize_t count = write(fd, bytes + written, static_cast<size_t>(length - written));
            if (count <= 0) break;
            written += count;
        }
    }
    close(fd);
    return written == static_cast<ssize_t>(line.length);
#else
    (void)inputKey;
    (void)event;
    return NO;
#endif
}
