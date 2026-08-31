/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: typed host input contract and mmap transport routing for guest events.
 * Changelog:
 * - 2026-08-29: document ordered bounded sidecars for large text commits.
 * - 2026-08-29: add a fixed-layout typed event API that avoids NSDictionary on hot paths.
 * - 2026-08-29: clarify lossless text and degraded fallback semantics.
 * - 2026-08-29: initial low-latency transport interface.
 */
#pragma once

#import <Foundation/Foundation.h>

#include <stdint.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(uint32_t, MOSAICGuestInputKind) {
    MOSAICGuestInputKindInvalid = 0,
    MOSAICGuestInputKindMouseMove = 1,
    MOSAICGuestInputKindMouseDown = 2,
    MOSAICGuestInputKindMouseUp = 3,
    MOSAICGuestInputKindScroll = 4,
    MOSAICGuestInputKindKeyDown = 5,
    MOSAICGuestInputKindKeyUp = 6,
    MOSAICGuestInputKindFlagsChanged = 7,
};

/// Fixed-layout host-side event description. This deliberately contains no
/// Objective-C object pointers so pointer/scroll producers can construct it on
/// the stack without ARC traffic or container allocation. Keyboard text is
/// supplied separately to MOSAICSendGuestTypedInputEvent.
typedef struct MOSAICGuestInputEvent {
    uint32_t kind;
    int32_t button;
    uint32_t buttons;
    uint32_t modifiers;
    uint32_t keyCode;
    uint8_t isRepeat;
    uint8_t reserved[3];
    double x;
    double y;
    double deltaX;
    double deltaY;
} MOSAICGuestInputEvent;

#if defined(__cplusplus)
static_assert(sizeof(MOSAICGuestInputEvent) == 56,
              "MOSAICGuestInputEvent ABI must remain fixed");
#else
_Static_assert(sizeof(MOSAICGuestInputEvent) == 56,
               "MOSAICGuestInputEvent ABI must remain fixed");
#endif

typedef NS_ENUM(NSInteger, MOSAICFastInputResult) {
    /// Event cannot use the normal binary data plane. Examples include invalid
    /// UTF-8 or text beyond the bounded sidecar limit; callers may use the
    /// compatibility JSON channel as a degraded fallback.
    MOSAICFastInputResultUnsupported = 0,
    /// Record was published to the mmap ring.
    MOSAICFastInputResultSent = 1,
    /// A move/scroll sample was intentionally shed under ring backpressure.
    MOSAICFastInputResultDroppedCoalescible = 2,
    /// Ring/app-group/sidecar setup is unavailable or a critical transition
    /// could not be queued. Use the compatibility JSON channel.
    MOSAICFastInputResultUnavailable = 3,
};

/// Sends one normalized pointer/scroll/key event. The normal path copies this
/// POD record directly into the mmap ring. UTF-8 text <=96 bytes is inline;
/// larger text up to the transport bound is written to a session-scoped
/// sidecar and referenced by the FIFO ring record, preserving ordering with
/// subsequent keys. NSDictionary/JSON is constructed only for degraded
/// transport failure or unsupported payloads. `characters` should be nil/empty
/// for pointer and scroll.
FOUNDATION_EXPORT BOOL MOSAICSendGuestTypedInputEvent(
    NSString* inputKey,
    const MOSAICGuestInputEvent* event,
    NSString* _Nullable characters);

/// Internal data-plane primitive. Product UI should call the policy-owning
/// typed entry point above. This is exposed for transport tests and the future
/// runner-slot migration where the app-group comes from a generation lease.
FOUNDATION_EXPORT MOSAICFastInputResult MOSAICSendGuestFastInputRecord(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    const MOSAICGuestInputEvent* event,
    NSString* _Nullable characters);

NS_ASSUME_NONNULL_END
