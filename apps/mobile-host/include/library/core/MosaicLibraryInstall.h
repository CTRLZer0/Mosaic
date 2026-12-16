// SPDX-License-Identifier: AGPL-3.0-only
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Read and deduplicate persisted library index records from `<applicationsRoot>/.library.json`.
/// Returns an empty array when the index file does not yet exist, or `nil` on read/parse error.
FOUNDATION_EXPORT NSArray<NSDictionary<NSString*, id>*>* _Nullable MOSAICLoadLibraryIndexRecords(
    NSURL* applicationsRoot,
    BOOL* _Nullable removedDuplicates,
    NSError* _Nullable * _Nullable error);

/// Atomically persist library index records into `<applicationsRoot>/.library.json`,
/// creating `applicationsRoot` if needed.
FOUNDATION_EXPORT BOOL MOSAICWriteLibraryIndexRecords(
    NSArray<NSDictionary<NSString*, id>*>* records,
    NSURL* applicationsRoot,
    NSError* _Nullable * _Nullable error);

/// Reconcile any interrupted `.mosaic-tx` bundle installation transactions inside `applicationsRoot`
/// against the committed `entryID` and `relativePath` sets loaded from `.library.json`.
FOUNDATION_EXPORT void MOSAICRecoverLibraryTransactions(
    NSURL* applicationsRoot,
    NSSet<NSString*>* committedEntryIDs,
    NSSet<NSString*>* committedRelativePaths);

/// Install a validated bundle and commit its library index under the caller's mutation lock.
/// Records a transaction marker so interrupted installs recover cleanly on relaunch, and keeps a
/// previous bundle available for rollback until the index write succeeds.
FOUNDATION_EXPORT BOOL MOSAICInstallLibraryBundle(
    NSURL* stagedBundle,
    NSURL* destination,
    NSString* _Nullable entryID,
    BOOL (^writeIndex)(NSError* _Nullable * _Nullable error),
    NSError* _Nullable * _Nullable error);

/// Persist a validated bundle and its library index first (optionally wrapped in `runLocked`
/// for caller synchronization), then run optional post-commit compaction outside the lock.
/// A failure or interruption during `compactBundle` never rolls back or fails the committed install.
FOUNDATION_EXPORT BOOL MOSAICInstallAndCompactLibraryBundle(
    NSURL* stagedBundle,
    NSURL* destination,
    NSString* _Nullable entryID,
    BOOL (^ _Nullable runLocked)(BOOL (^installStep)(NSError* _Nullable * _Nullable error),
                                   NSError* _Nullable * _Nullable error),
    BOOL (^writeIndex)(NSError* _Nullable * _Nullable error),
    void (^ _Nullable compactBundle)(NSURL* installedBundle),
    NSError* _Nullable * _Nullable error);

NS_ASSUME_NONNULL_END
