/*
 * Mosaic — Qt QPA guest staging.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Exact-minor Qt platform-plugin substitution. Unknown/missing Qt ABI families
 * deliberately remain on qcocoa rather than being approximated.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Returns the exact packaged Mosaic QPA Mach-O when `guestDylib` is qcocoa and
/// its QtCore load command proves a supported, packaged minor ABI. `guestPath`
/// is used as an additional identity proof because Qt platform plugins may be
/// MH_BUNDLE images without LC_ID_DYLIB. Returns nil for non-qcocoa images and
/// unsupported/missing families. The returned bytes still pass through the
/// normal Mosaic iOS Mach-O patch/sign pipeline.
FOUNDATION_EXPORT NSData* _Nullable MOSAICQtQPAReplacementForGuestDylib(
    NSData* guestDylib,
    NSString* _Nullable guestPath,
    NSString* _Nullable * _Nullable diagnostic);

/// Filesystem staging helper retained for tooling/tests. Normal guest launch
/// uses the byte-level substitution above from the dependency patch pipeline,
/// avoiding a second filesystem mutation pass.
FOUNDATION_EXPORT BOOL MOSAICStageQtPlatformBackend(
    NSURL* guestBundleURL,
    void (^ _Nullable outputHandler)(NSString* line),
    NSError** error);

NS_ASSUME_NONNULL_END
