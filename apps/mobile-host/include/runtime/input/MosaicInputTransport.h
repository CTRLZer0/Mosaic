/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: typed host input contract and mmap transport routing for guest events.
 * Changelog:
 * - 2026-08-31: carry frontend-resolved multi-click count without growing the ABI.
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
    /// Frontend-resolved click sequence count for pointer transitions. Zero is
    /// accepted from legacy producers and normalized to one for button events.
    uint8_t clickCount;
    uint8_t reserved[2];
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
    MOSAICFastInputResultUnsupported = 0,
    MOSAICFastInputResultSent = 1,
    MOSAICFastInputResultDroppedCoalescible = 2,
    MOSAICFastInputResultUnavailable = 3,
};

FOUNDATION_EXPORT BOOL MOSAICSendGuestTypedInputEvent(
    NSString* inputKey,
    const MOSAICGuestInputEvent* event,
    NSString* _Nullable characters);

FOUNDATION_EXPORT MOSAICFastInputResult MOSAICSendGuestFastInputRecord(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    const MOSAICGuestInputEvent* event,
    NSString* _Nullable characters);

NS_ASSUME_NONNULL_END
