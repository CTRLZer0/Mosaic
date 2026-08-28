/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps high-frequency normalized guest events onto the shared-memory
 * input ring while leaving rare control messages on the JSON control plane.
 * Changelog:
 * - 2026-08-29: initial low-latency transport interface.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICFastInputResult) {
    MOSAICFastInputResultUnsupported = 0,
    MOSAICFastInputResultSent = 1,
    MOSAICFastInputResultDroppedCoalescible = 2,
    MOSAICFastInputResultUnavailable = 3,
};

/// Attempts to send one high-frequency guest input event through the mmap ring.
/// Unsupported control messages and critical-event transport failures should
/// fall back to MOSAICSendGuestInputEvent's JSON control channel.
MOSAICFastInputResult MOSAICSendGuestFastInputEvent(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    NSDictionary<NSString*, id>* event);

NS_ASSUME_NONNULL_END
