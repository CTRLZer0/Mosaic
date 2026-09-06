/*
 * Mosaic — MDM desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>

// DiskManagement.framework is private to macOS. Xcode's IDEKit/DVTFoundation
// only require DMManager during bootstrap to describe the storage hosting
// Xcode/projects. Keep the object ABI typed and conservative: iPad storage is
// internal solid-state storage, while DADiskRef-producing desktop operations
// have no meaningful iOS equivalent and fail closed with nil.
@interface DMManager : NSObject
- (void)setDefaultDASession:(const void*)session;
- (void)done;
- (CFTypeRef)copyRootDisk:(NSError**)error;
- (CFTypeRef)copyDiskForPath:(NSString*)path error:(NSError**)error;
- (BOOL)isOnSameWholeDiskAsRoot:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isAppleDiskImage:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isNetworkDisk:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isSolidStateDisk:(CFTypeRef)disk error:(NSError**)error;
- (BOOL)isInternalDisk:(CFTypeRef)disk error:(NSError**)error;
@end

@implementation DMManager
- (void)setDefaultDASession:(const void*)session { (void)session; }
- (void)done {}
- (CFTypeRef)copyRootDisk:(NSError**)error {
    if (error != NULL) *error = nil;
    return NULL;
}
- (CFTypeRef)copyDiskForPath:(NSString*)path error:(NSError**)error {
    (void)path;
    if (error != NULL) *error = nil;
    return NULL;
}
- (BOOL)isOnSameWholeDiskAsRoot:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
- (BOOL)isAppleDiskImage:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return NO;
}
- (BOOL)isNetworkDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return NO;
}
- (BOOL)isSolidStateDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
- (BOOL)isInternalDisk:(CFTypeRef)disk error:(NSError**)error {
    (void)disk;
    if (error != NULL) *error = nil;
    return YES;
}
@end
