/*
 * Mosaic — bounded, descriptor-anchored mobile control-plane file I/O.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static inline BOOL MOSAICControlTokenIsSafe(NSString* _Nullable value) {
    if (![value isKindOfClass:NSString.class] || value.length == 0 ||
        [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 128) return NO;
    const char* bytes = value.UTF8String;
    if (bytes == nullptr || bytes[0] == '\0') return NO;
    for (const unsigned char* cursor = (const unsigned char*)bytes; *cursor != 0; ++cursor) {
        const unsigned char c = *cursor;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return NO;
    }
    return YES;
}

static inline BOOL MOSAICControlFileNameIsSafe(NSString* _Nullable value) {
    if (![value isKindOfClass:NSString.class] || value.length == 0 ||
        [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 255 ||
        [value isEqualToString:@"."] || [value isEqualToString:@".."] ||
        [value rangeOfString:@"/"].location != NSNotFound) return NO;
    return value.fileSystemRepresentation != nullptr;
}

static inline int MOSAICOpenControlDirectory(NSURL* _Nullable directory) {
    if (directory == nil || !directory.isFileURL) return -1;
    int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = open(directory.path.fileSystemRepresentation, flags);
    if (fd < 0) return -1;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || !S_ISDIR(attributes.st_mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline NSData* _Nullable MOSAICReadControlDataAt(
    int directoryFD, NSString* _Nullable fileName, NSUInteger maximumBytes) {
    if (directoryFD < 0 || !MOSAICControlFileNameIsSafe(fileName) || maximumBytes == 0) return nil;
    int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = openat(directoryFD, fileName.fileSystemRepresentation, flags);
    if (fd < 0) return nil;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
        attributes.st_nlink != 1 || attributes.st_size < 0 ||
        (uint64_t)attributes.st_size > (uint64_t)maximumBytes) {
        close(fd);
        return nil;
    }
    NSMutableData* data = [NSMutableData dataWithLength:(NSUInteger)attributes.st_size];
    uint8_t* cursor = (uint8_t*)data.mutableBytes;
    NSUInteger offset = 0;
    while (offset < data.length) {
        const ssize_t count = read(fd, cursor + offset, data.length - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { close(fd); return nil; }
        offset += (NSUInteger)count;
    }
    close(fd);
    return data;
}

static inline NSData* _Nullable MOSAICReadControlData(
    NSURL* _Nullable directory, NSString* _Nullable fileName, NSUInteger maximumBytes) {
    const int directoryFD = MOSAICOpenControlDirectory(directory);
    if (directoryFD < 0) return nil;
    NSData* data = MOSAICReadControlDataAt(directoryFD, fileName, maximumBytes);
    close(directoryFD);
    return data;
}

static inline BOOL MOSAICWriteControlData(
    NSURL* _Nullable directory, NSString* _Nullable fileName,
    NSData* _Nullable data, NSUInteger maximumBytes) {
    if (!MOSAICControlFileNameIsSafe(fileName) || data == nil || maximumBytes == 0 ||
        data.length > maximumBytes) return NO;
    const int directoryFD = MOSAICOpenControlDirectory(directory);
    if (directoryFD < 0) return NO;
    NSString* temporaryName = [NSString stringWithFormat:@".mosaic-control-%@.tmp", NSUUID.UUID.UUIDString];
    int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = openat(directoryFD, temporaryName.fileSystemRepresentation, flags, 0600);
    if (fd < 0) { close(directoryFD); return NO; }
    const uint8_t* cursor = (const uint8_t*)data.bytes;
    NSUInteger offset = 0;
    BOOL ok = YES;
    while (offset < data.length) {
        const ssize_t count = write(fd, cursor + offset, data.length - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { ok = NO; break; }
        offset += (NSUInteger)count;
    }
    if (ok && fsync(fd) != 0) ok = NO;
    if (close(fd) != 0) ok = NO;
    if (ok && renameat(directoryFD, temporaryName.fileSystemRepresentation,
                       directoryFD, fileName.fileSystemRepresentation) != 0) ok = NO;
    if (!ok) (void)unlinkat(directoryFD, temporaryName.fileSystemRepresentation, 0);
    else (void)fsync(directoryFD);
    close(directoryFD);
    return ok;
}

static inline NSDictionary* _Nullable MOSAICReadControlPlist(
    NSURL* _Nullable directory, NSString* _Nullable fileName, NSUInteger maximumBytes) {
    NSData* data = MOSAICReadControlData(directory, fileName, maximumBytes);
    if (data == nil) return nil;
    NSError* error = nil;
    id plist = [NSPropertyListSerialization propertyListWithData:data
        options:NSPropertyListImmutable format:nil error:&error];
    return [plist isKindOfClass:NSDictionary.class] ? (NSDictionary*)plist : nil;
}

static inline BOOL MOSAICWriteControlPlist(
    NSURL* _Nullable directory, NSString* _Nullable fileName,
    NSDictionary* _Nullable plist, NSUInteger maximumBytes) {
    if (![plist isKindOfClass:NSDictionary.class] || maximumBytes == 0) return NO;
    NSError* error = nil;
    NSData* data = [NSPropertyListSerialization dataWithPropertyList:plist
        format:NSPropertyListBinaryFormat_v1_0 options:0 error:&error];
    return data != nil && MOSAICWriteControlData(directory, fileName, data, maximumBytes);
}
