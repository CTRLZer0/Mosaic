/*
 * Mosaic — mobile virtual filesystem facade.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: curated Finder/Terminal namespace over Mosaic-owned storage only.
 * Changelog:
 * - 2026-09-07: add a standard Darwin/Unix guest namespace and configurable guest home.
 * - 2026-08-29: expose safe empty-file creation for the native file explorer.
 * - 2026-08-28: initial implementation.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MosaicVirtualFileSystemDidChangeNotification;

typedef NS_ENUM(NSInteger, MosaicVFSLocationKind) {
    MosaicVFSLocationKindRoot = 0,
    MosaicVFSLocationKindApplications,
    MosaicVFSLocationKindFiles,
    MosaicVFSLocationKindAppData,
    MosaicVFSLocationKindShared,
    MosaicVFSLocationKindOther,
};

@interface MosaicVFSNode : NSObject
@property(nonatomic, copy) NSString* name;
@property(nonatomic, copy) NSString* virtualPath;
@property(nonatomic, strong, nullable) NSURL* backingURL;
@property(nonatomic, assign, getter=isDirectory) BOOL directory;
@property(nonatomic, assign, getter=isPackage) BOOL package;
@property(nonatomic, assign, getter=isReadOnly) BOOL readOnly;
@property(nonatomic, assign) uint64_t size;
@property(nonatomic, strong, nullable) NSDate* modifiedAt;
@property(nonatomic, assign) MosaicVFSLocationKind locationKind;
@end

/// Curated namespace intentionally limited to Mosaic-owned storage. It never
/// resolves paths outside Mosaic's sandbox and never exposes arbitrary iOS
/// filesystem roots. `/Applications` is read-only by policy so Finder/Terminal
/// cannot invalidate prepared guest bundles accidentally.
@interface MosaicVirtualFileSystem : NSObject

+ (instancetype)sharedFileSystem;

@property(nonatomic, readonly) NSURL* backingRootURL;
@property(nonatomic, readonly) NSURL* filesURL;
@property(nonatomic, readonly) NSURL* applicationsURL;
@property(nonatomic, readonly) NSURL* appDataURL;
@property(nonatomic, readonly) NSURL* sharedURL;
@property(nonatomic, readonly, copy) NSString* guestUsername;
@property(nonatomic, readonly) NSURL* guestHomeURL;

/// Reconciles the standard guest namespace with the current guest username.
/// Renaming the username preserves the existing home directory when possible.
- (void)refreshGuestNamespace;

- (NSArray<MosaicVFSNode*>*)rootNodes;
- (NSArray<MosaicVFSNode*>*)childrenAtVirtualPath:(NSString*)virtualPath
                                             error:(NSError* _Nullable * _Nullable)error;
- (nullable MosaicVFSNode*)nodeAtVirtualPath:(NSString*)virtualPath
                                       error:(NSError* _Nullable * _Nullable)error;
- (nullable NSURL*)backingURLForVirtualPath:(NSString*)virtualPath
                                      error:(NSError* _Nullable * _Nullable)error;
- (nullable NSString*)virtualPathForBackingURL:(NSURL*)url;
- (BOOL)isWritableVirtualPath:(NSString*)virtualPath;

- (BOOL)createDirectoryNamed:(NSString*)name
            inVirtualDirectory:(NSString*)directoryPath
                         error:(NSError* _Nullable * _Nullable)error;
- (BOOL)createEmptyFileNamed:(NSString*)name
          inVirtualDirectory:(NSString*)directoryPath
                       error:(NSError* _Nullable * _Nullable)error;
- (BOOL)renameNodeAtVirtualPath:(NSString*)path
                         toName:(NSString*)newName
                          error:(NSError* _Nullable * _Nullable)error;
- (BOOL)removeNodeAtVirtualPath:(NSString*)path
                          error:(NSError* _Nullable * _Nullable)error;
- (BOOL)copyNodeAtVirtualPath:(NSString*)sourcePath
               toDirectoryPath:(NSString*)destinationDirectory
                         error:(NSError* _Nullable * _Nullable)error;
- (BOOL)moveNodeAtVirtualPath:(NSString*)sourcePath
               toDirectoryPath:(NSString*)destinationDirectory
                         error:(NSError* _Nullable * _Nullable)error;

@end

NS_ASSUME_NONNULL_END
