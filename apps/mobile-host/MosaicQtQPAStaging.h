/*
 * Mosaic — Qt QPA guest staging.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Stages an exact-minor Mosaic Qt platform plugin into a temporary guest bundle
 * before the normal Mach-O patch/sign pass. Unknown/missing Qt ABI families are
 * deliberately left on qcocoa rather than approximated.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Replaces every qcocoa platform plugin in `guestBundleURL` with the exact
/// packaged Mosaic Qt QPA facade when a supported Qt minor can be proven from
/// the guest Mach-O metadata. Returns NO only for a staging failure after a
/// compatible facade was selected; unsupported/missing facades are safe no-ops.
FOUNDATION_EXPORT BOOL MOSAICStageQtPlatformBackend(
    NSURL* guestBundleURL,
    void (^ _Nullable outputHandler)(NSString* line),
    NSError** error);

NS_ASSUME_NONNULL_END
