/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps high-frequency normalized guest events onto the shared-memory
 * input ring while leaving rare control messages on the JSON control plane.
 * Changelog:
 * - 2026-08-29: clarify lossless text and degraded fallback semantics.
 * - 2026-08-29: initial low-latency transport interface.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICFastInputResult) {
    /// Event does not belong on the fixed binary data plane (for example a
    /// control message or an oversized text commit). Use JSON unchanged.
    MOSAICFastInputResultUnsupported = 0,
    /// Record was published to the mmap ring.
    MOSAICFastInputResultSent = 1,
    /// A move/scroll sample was intentionally shed under ring backpressure.
    MOSAICFastInputResultDroppedCoalescible = 2,
    /// Ring/app-group mapping is unavailable or a critical transition could
    /// not be queued. Use the compatibility JSON channel.
    MOSAICFastInputResultUnavailable = 3,
};

/// Attempts to send one high-frequency guest input event through the mmap ring.
/// Unsupported control/oversized-text messages and critical-event transport
/// failures must fall back to MOSAICSendGuestInputEvent's JSON control path.
MOSAICFastInputResult MOSAICSendGuestFastInputEvent(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    NSDictionary<NSString*, id>* event);

NS_ASSUME_NONNULL_END
