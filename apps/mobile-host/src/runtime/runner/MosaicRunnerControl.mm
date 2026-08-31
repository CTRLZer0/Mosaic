/*
 * Mosaic — generation-bound runner control channel.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: writes bounded process-control requests into an exact runner lease.
 * Changelog:
 * - 2026-08-31: wake the exact runner after publishing a termination request.
 * - 2026-08-29: make the iOS compilation boundary explicit.
 * - 2026-08-29: initial controlled termination request.
 */
#import "MosaicLaunch.h"

#import <Foundation/Foundation.h>
#import <TargetConditionals.h>

#include <errno.h>
#include <fcntl.h>
#include <notify.h>
#include <sys/stat.h>
#include <unistd.h>

#import "MosaicRunnerTransport.h"

static int MosaicOpenDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    int fd = openat(parentFD, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st = {};
    if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

BOOL MOSAICRequestGuestTermination(NSString* inputKey, NSString* reason) {
#if TARGET_OS_IOS
    NSUInteger slot = 0;
    uint64_t generation = 0;
    if (!MOSAICRunnerTransportKeyParse(inputKey, &slot, &generation)) return NO;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(inputKey);
    if (appGroup.length == 0) return NO;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroup];
    if (groupURL == nil) return NO;

    int groupFD = open(groupURL.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return NO;
    int runnerFD = MosaicOpenDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return NO;
    int requestsFD = MosaicOpenDirectoryAt(runnerFD, "requests");
    close(runnerFD);
    if (requestsFD < 0) return NO;
    int requestFD = MosaicOpenDirectoryAt(requestsFD, inputKey.UTF8String);
    close(requestsFD);
    if (requestFD < 0) return NO;

    NSString* boundedReason = reason.length > 0 ? reason : @"Terminazione richiesta da Mosaic.";
    if (boundedReason.length > 1024) boundedReason = [boundedReason substringToIndex:1024];
    NSData* payload = [boundedReason dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
    if (payload.length == 0) payload = [@"Terminazione richiesta da Mosaic."
        dataUsingEncoding:NSUTF8StringEncoding];

    int fd = openat(requestFD, "terminate.request",
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0 && errno == EEXIST) {
        close(requestFD);
        return YES;
    }
    if (fd < 0) {
        close(requestFD);
        return NO;
    }

    const uint8_t* bytes = (const uint8_t*)payload.bytes;
    size_t offset = 0;
    while (offset < payload.length) {
        ssize_t count = write(fd, bytes + offset, payload.length - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        offset += (size_t)count;
    }
    BOOL ok = offset == payload.length && fsync(fd) == 0;
    close(fd);
    if (!ok) unlinkat(requestFD, "terminate.request", 0);
    close(requestFD);
    if (ok) {
        NSString* wakeName = [@"dev.mosaic.terminate." stringByAppendingString:inputKey];
        (void)notify_post(wakeName.UTF8String);
    }
    (void)slot; (void)generation;
    return ok;
#else
    (void)inputKey; (void)reason;
    return NO;
#endif
}
