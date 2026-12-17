/*
 * Mosaic — compact application storage.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Keeps .app bundles as ordinary directories and regular files while using
 * APFS copy-on-write clones to share identical file payloads transparently.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSErrorDomain const MOSAICCompactStorageErrorDomain;

@interface MOSAICCompactStorageResult : NSObject
@property(nonatomic, readonly) NSUInteger filesScanned;
@property(nonatomic, readonly) NSUInteger eligibleFiles;
@property(nonatomic, readonly) NSUInteger clonedFiles;
@property(nonatomic, readonly) NSUInteger exactClonedFiles;
@property(nonatomic, readonly) NSUInteger deltaClonedFiles;
@property(nonatomic, readonly) NSUInteger reusedCompactedFiles;
@property(nonatomic, readonly) NSUInteger bundlesScanned;
@property(nonatomic, readonly) NSUInteger bundlesCompacted;
@property(nonatomic, readonly) NSUInteger hashFailures;
@property(nonatomic, readonly) NSUInteger cloneFailures;
@property(nonatomic, readonly) uint64_t logicalBytesScanned;
@property(nonatomic, readonly) uint64_t eligibleBytes;
/// Payload bytes read by full-file SHA-256. A well-filtered maintenance pass
/// keeps this far below `eligibleBytes` when most files are unique.
@property(nonatomic, readonly) uint64_t fullHashBytes;
/// Bytes read by lightweight sample fingerprints / similarity probes.
@property(nonatomic, readonly) uint64_t sampledBytes;
/// Logical payload bytes now backed by APFS clones. This is an estimate of
/// physical savings because APFS does not expose exclusive-block accounting.
@property(nonatomic, readonly) uint64_t estimatedSavedBytes;
/// Bytes kept shared specifically by delta clones after changed ranges were
/// rewritten copy-on-write. Included in `estimatedSavedBytes`.
@property(nonatomic, readonly) uint64_t deltaSharedBytes;
@end

@interface MOSAICCompactStorageStatistics : NSObject
@property(nonatomic, readonly) NSUInteger indexedFiles;
@property(nonatomic, readonly) NSUInteger exactSharedFiles;
@property(nonatomic, readonly) NSUInteger deltaSharedFiles;
@property(nonatomic, readonly) uint64_t logicalBytes;
@property(nonatomic, readonly) uint64_t estimatedSavedBytes;
@property(nonatomic, readonly) uint64_t exactSavedBytes;
@property(nonatomic, readonly) uint64_t deltaSavedBytes;
@property(nonatomic, strong, readonly, nullable) NSDate* lastMaintenanceAt;
@end

@interface MOSAICCompactStorage : NSObject
+ (instancetype)sharedStorage;

/// Deduplicates regular files inside `bundleURL` using APFS clones of verified
/// SHA-256-identical files already under `applicationsRoot`. The bundle keeps
/// its original directory/file representation and remains directly mmap-able.
/// Per-file optimization failures are non-fatal and reported in the result.
- (MOSAICCompactStorageResult*)compactBundleAtURL:(NSURL*)bundleURL
                                applicationsRoot:(NSURL*)applicationsRoot
                                           error:(NSError* _Nullable * _Nullable)error;

/// Same as `compactBundleAtURL:applicationsRoot:error:`, but stops between
/// files when `shouldContinue` returns `NO` and reports cancellation via `error`.
- (MOSAICCompactStorageResult*)compactBundleAtURL:(NSURL*)bundleURL
                                applicationsRoot:(NSURL*)applicationsRoot
                                  shouldContinue:(BOOL (^ _Nullable)(void))shouldContinue
                                           error:(NSError* _Nullable * _Nullable)error;

/// Adds a bundle to the content index without changing any of its files. This
/// is used to make a transactional backup available as a clone source while a
/// replacement bundle is installed.
- (BOOL)indexBundleAtURL:(NSURL*)bundleURL
        applicationsRoot:(NSURL*)applicationsRoot
                   error:(NSError* _Nullable * _Nullable)error;

/// Removes cache references owned by a deleted bundle. The on-disk index is a
/// rebuildable optimization cache; deleting it never affects installed apps.
- (void)forgetBundleAtURL:(NSURL*)bundleURL
         applicationsRoot:(NSURL*)applicationsRoot;

/// Re-optimizes every installed .app using one catalog transaction. Existing
/// valid clone records are reused without rehashing or rewriting their files.
- (MOSAICCompactStorageResult*)compactApplicationsRoot:(NSURL*)applicationsRoot
                                                 error:(NSError* _Nullable * _Nullable)error;

/// Reads current catalog metrics using filesystem fingerprints only. No file
/// payload is hashed and no application file is modified by this operation.
- (MOSAICCompactStorageStatistics*)statisticsForApplicationsRoot:(NSURL*)applicationsRoot
                                                           error:(NSError* _Nullable * _Nullable)error;

@end

NS_ASSUME_NONNULL_END
