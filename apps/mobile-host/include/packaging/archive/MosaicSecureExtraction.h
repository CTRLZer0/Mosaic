/*
 * Mosaic — descriptor-anchored archive extraction helpers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

#include <cerrno>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

NS_ASSUME_NONNULL_BEGIN

static inline BOOL MOSAICExtractionComponentIsSafe(NSString* component) {
    if (![component isKindOfClass:NSString.class] || component.length == 0 ||
        [component isEqualToString:@"."] || [component isEqualToString:@".."] ||
        [component rangeOfString:@"/"].location != NSNotFound) return NO;
    return component.fileSystemRepresentation != nullptr;
}

static inline int MOSAICOpenExtractionRoot(NSURL* rootURL) {
    if (rootURL == nil || !rootURL.isFileURL || !rootURL.path.isAbsolutePath) return -1;
    const char* requested = rootURL.path.fileSystemRepresentation;
    struct stat requestedAttributes = {};
    if (requested == nullptr || lstat(requested, &requestedAttributes) != 0 ||
        S_ISLNK(requestedAttributes.st_mode) || !S_ISDIR(requestedAttributes.st_mode)) return -1;
    char canonical[PATH_MAX];
    if (realpath(requested, canonical) == nullptr) return -1;
    NSString* canonicalPath = [NSString stringWithUTF8String:canonical];
    if (canonicalPath.length == 0) return -1;
    int current = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (current < 0) return -1;
    for (NSString* component in canonicalPath.pathComponents) {
        if ([component isEqualToString:@"/"] || component.length == 0) continue;
        if (!MOSAICExtractionComponentIsSafe(component)) { close(current); return -1; }
        int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        const int next = openat(current, component.fileSystemRepresentation, flags);
        close(current);
        if (next < 0) return -1;
        struct stat attributes = {};
        if (fstat(next, &attributes) != 0 || !S_ISDIR(attributes.st_mode)) {
            close(next);
            return -1;
        }
        current = next;
    }
    return current;
}

static inline int MOSAICOpenExtractionSubdirectory(int parentFD, NSString* component,
                                                   BOOL create) {
    if (parentFD < 0 || !MOSAICExtractionComponentIsSafe(component)) return -1;
    int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = openat(parentFD, component.fileSystemRepresentation, flags);
    if (fd < 0 && create && errno == ENOENT) {
        if (mkdirat(parentFD, component.fileSystemRepresentation, 0700) != 0 && errno != EEXIST)
            return -1;
        fd = openat(parentFD, component.fileSystemRepresentation, flags);
    }
    if (fd < 0) return -1;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || !S_ISDIR(attributes.st_mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline BOOL MOSAICSecureEnsureExtractionDirectory(NSURL* rootURL,
                                                          NSString* relativePath) {
    if (relativePath.length == 0 || relativePath.isAbsolutePath) return NO;
    int current = MOSAICOpenExtractionRoot(rootURL);
    if (current < 0) return NO;
    for (NSString* component in relativePath.pathComponents) {
        if (component.length == 0) continue;
        const int next = MOSAICOpenExtractionSubdirectory(current, component, YES);
        close(current);
        if (next < 0) return NO;
        current = next;
    }
    close(current);
    return YES;
}
static inline BOOL MOSAICSecureWriteExtractionFile(NSURL* rootURL, NSString* relativePath,
                                                   NSData* data) {
    if (relativePath.length == 0 || relativePath.isAbsolutePath || data == nil) return NO;
    NSArray<NSString*>* components = relativePath.pathComponents;
    if (components.count == 0) return NO;
    int current = MOSAICOpenExtractionRoot(rootURL);
    if (current < 0) return NO;
    for (NSUInteger index = 0; index + 1 < components.count; ++index) {
        NSString* component = components[index];
        if (component.length == 0) continue;
        const int next = MOSAICOpenExtractionSubdirectory(current, component, YES);
        close(current);
        if (next < 0) return NO;
        current = next;
    }
    NSString* leaf = components.lastObject;
    if (!MOSAICExtractionComponentIsSafe(leaf)) { close(current); return NO; }
    (void)unlinkat(current, leaf.fileSystemRepresentation, 0);
    int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = openat(current, leaf.fileSystemRepresentation, flags, 0600);
    if (fd < 0) { close(current); return NO; }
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
    if (!ok) (void)unlinkat(current, leaf.fileSystemRepresentation, 0);
    close(current);
    return ok;
}

static inline int MOSAICOpenExtractionParent(NSURL* rootURL, NSString* relativePath,
                                             NSString* _Nullable * _Nullable leafOut) {
    if (relativePath.length == 0 || relativePath.isAbsolutePath) return -1;
    NSArray<NSString*>* components = relativePath.pathComponents;
    if (components.count == 0) return -1;
    NSString* leaf = components.lastObject;
    if (!MOSAICExtractionComponentIsSafe(leaf)) return -1;
    int current = MOSAICOpenExtractionRoot(rootURL);
    if (current < 0) return -1;
    for (NSUInteger index = 0; index + 1 < components.count; ++index) {
        NSString* component = components[index];
        if (component.length == 0) continue;
        const int next = MOSAICOpenExtractionSubdirectory(current, component, YES);
        close(current);
        if (next < 0) return -1;
        current = next;
    }
    if (leafOut != nullptr) *leafOut = leaf;
    return current;
}

static inline int MOSAICSecureCreateExtractionFile(NSURL* rootURL, NSString* relativePath,
                                                   mode_t mode) {
    NSString* leaf = nil;
    const int parent = MOSAICOpenExtractionParent(rootURL, relativePath, &leaf);
    if (parent < 0) return -1;
    (void)unlinkat(parent, leaf.fileSystemRepresentation, 0);
    int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = openat(parent, leaf.fileSystemRepresentation, flags, mode);
    close(parent);
    return fd;
}

static inline BOOL MOSAICSecureCreateExtractionSymlink(NSURL* rootURL, NSString* relativePath,
                                                       NSString* target) {
    if (target.length == 0) return NO;
    NSString* leaf = nil;
    const int parent = MOSAICOpenExtractionParent(rootURL, relativePath, &leaf);
    if (parent < 0) return NO;
    (void)unlinkat(parent, leaf.fileSystemRepresentation, 0);
    const int result = symlinkat(target.fileSystemRepresentation, parent,
                                 leaf.fileSystemRepresentation);
    close(parent);
    return result == 0;
}

static inline BOOL MOSAICSecureSetExtractionMode(NSURL* rootURL, NSString* relativePath,
                                                 mode_t mode, BOOL directory) {
    NSString* leaf = nil;
    const int parent = MOSAICOpenExtractionParent(rootURL, relativePath, &leaf);
    if (parent < 0) return NO;
    int flags = O_RDONLY | O_CLOEXEC;
    if (directory) flags |= O_DIRECTORY;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = openat(parent, leaf.fileSystemRepresentation, flags);
    close(parent);
    if (fd < 0) return NO;
    struct stat attributes = {};
    const BOOL typeMatches = fstat(fd, &attributes) == 0 &&
        (directory ? S_ISDIR(attributes.st_mode) : S_ISREG(attributes.st_mode));
    const BOOL ok = typeMatches && fchmod(fd, mode) == 0;
    close(fd);
    return ok;
}

static inline BOOL MOSAICSecureLinkExtractionFile(NSURL* rootURL, NSString* sourcePath,
                                                  NSString* destinationPath) {
    NSString* sourceLeaf = nil;
    NSString* destinationLeaf = nil;
    const int sourceParent = MOSAICOpenExtractionParent(rootURL, sourcePath, &sourceLeaf);
    if (sourceParent < 0) return NO;
    int sourceFlags = O_RDONLY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    sourceFlags |= O_NOFOLLOW;
#endif
    const int sourceFD = openat(sourceParent, sourceLeaf.fileSystemRepresentation, sourceFlags);
    struct stat sourceAttributes = {};
    if (sourceFD < 0 || fstat(sourceFD, &sourceAttributes) != 0 ||
        !S_ISREG(sourceAttributes.st_mode)) {
        if (sourceFD >= 0) close(sourceFD);
        close(sourceParent);
        return NO;
    }
    const int destinationParent = MOSAICOpenExtractionParent(rootURL, destinationPath,
                                                              &destinationLeaf);
    if (destinationParent < 0) {
        close(sourceFD); close(sourceParent); return NO;
    }
    (void)unlinkat(destinationParent, destinationLeaf.fileSystemRepresentation, 0);
    BOOL ok = linkat(sourceParent, sourceLeaf.fileSystemRepresentation,
                     destinationParent, destinationLeaf.fileSystemRepresentation, 0) == 0;
    struct stat destinationAttributes = {};
    if (ok) {
        ok = fstatat(destinationParent, destinationLeaf.fileSystemRepresentation,
                     &destinationAttributes, AT_SYMLINK_NOFOLLOW) == 0 &&
             S_ISREG(destinationAttributes.st_mode) &&
             destinationAttributes.st_dev == sourceAttributes.st_dev &&
             destinationAttributes.st_ino == sourceAttributes.st_ino;
        if (!ok) (void)unlinkat(destinationParent, destinationLeaf.fileSystemRepresentation, 0);
    }
    close(destinationParent);
    close(sourceFD);
    close(sourceParent);
    return ok;
}

NS_ASSUME_NONNULL_END
