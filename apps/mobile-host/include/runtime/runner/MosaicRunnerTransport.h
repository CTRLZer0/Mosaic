/*
 * Mosaic — runner transport identity contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generation-bound slot/input-key naming shared by mobile host paths.
 * Changelog:
 * - 2026-08-29: initial slot + generation transport identity contract.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Returns the slot app-group encoded by a generation-bound input key.
/// Valid keys use `s<slot>-g<generation>-<uuid>` where slot is 0...3 and
/// generation is non-zero. Returns nil for malformed/legacy keys.
FOUNDATION_EXPORT NSString* _Nullable MOSAICRunnerAppGroupForInputKey(NSString* inputKey);

/// Creates one collision-resistant transport key for an exact runner lease.
/// The returned value contains only filename-safe ASCII characters.
FOUNDATION_EXPORT NSString* MOSAICRunnerTransportKey(NSUInteger slotIndex,
                                                     uint64_t generation);

/// Parses and validates the slot/generation prefix of a transport key.
FOUNDATION_EXPORT BOOL MOSAICRunnerTransportKeyParse(NSString* inputKey,
                                                     NSUInteger* _Nullable slotIndex,
                                                     uint64_t* _Nullable generation);

NS_ASSUME_NONNULL_END
