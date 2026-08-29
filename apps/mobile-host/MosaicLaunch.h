/*
 * Mosaic — guest launch bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preparation, staging and execution-request transport.
 * Changelog:
 * - 2026-08-29: document the mmap input data plane and JSON control fallback.
 * - 2026-08-27: make AOT preparation part of the launch pipeline.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Outcome of launching a guest bundle, ready for presentation.
@interface MOSAICGuestLaunchResult : NSObject
@property(nonatomic, assign) BOOL ran;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* message;
@property(nonatomic, assign) NSTimeInterval duration;
/// UUID of the shared input stream consumed by the runner while this guest is
/// alive. It is nil when preparation fails before the extension starts.
@property(nonatomic, copy, nullable) NSString* inputKey;
/// YES when the runner remains alive after the initial launch result. The
/// caller must keep the run session open until the termination callback.
@property(nonatomic, assign) BOOL remainsRunning;
@end

typedef void (^MOSAICGuestTerminationHandler)(MOSAICGuestLaunchResult* result);

/// Launches a guest bundle without any debugger: extracts the Mach-O from the
/// AOT image, converts it to a signed dylib (with the host's certificate) and
/// dlopens it, jumping to its LC_MAIN entry point. The prepared dylib is
/// cached at Contents/Resources/Mosaic/main.dylib. Executes synchronously.
/// `outputHandler` (optional) is invoked on an arbitrary queue with lines the
/// guest writes to stdout/stderr.
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchGuest(
    NSString* bundlePath, NSArray<NSString*>* arguments,
    void (^_Nullable outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler _Nullable terminationHandler);

/// Routes one normalized event to the active guest input session.
/// High-frequency pointer, scroll and key events use the persistent mmap ring
/// when available; rare control messages and degraded transport failures use
/// the bounded JSONL compatibility channel. Returns NO only when neither path
/// can accept the event.
FOUNDATION_EXPORT BOOL MOSAICSendGuestInputEvent(
    NSString* inputKey, NSDictionary<NSString*, id>* event);

NS_ASSUME_NONNULL_END
