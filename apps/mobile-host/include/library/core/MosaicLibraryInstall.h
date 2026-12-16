// SPDX-License-Identifier: AGPL-3.0-only
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Install a validated bundle and commit its library index under the caller's mutation lock.
/// Keep a previous bundle available for rollback until the index write succeeds.
FOUNDATION_EXPORT BOOL MOSAICInstallLibraryBundle(
    NSURL* stagedBundle, NSURL* destination,
    BOOL (^writeIndex)(NSError* _Nullable * _Nullable error),
    NSError* _Nullable * _Nullable error);

NS_ASSUME_NONNULL_END
