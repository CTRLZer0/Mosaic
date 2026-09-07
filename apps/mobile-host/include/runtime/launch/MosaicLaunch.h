/*
 * Mosaic — guest launch bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preparation, staging and execution-request transport.
 * Changelog:
 * - 2026-08-29: expose generation-bound process termination control.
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
/// Process exit code for authoritative terminal results.
@property(nonatomic, assign) NSInteger exitCode;
/// Generation-bound input/transport key consumed by the isolated runner while
/// this guest is alive. It is nil when preparation fails before the extension starts.
@property(nonatomic, copy, nullable) NSString* inputKey;
/// YES when the runner remains alive after the initial launch result. The
/// caller must keep the run session open until the termination callback.
@property(nonatomic, assign) BOOL remainsRunning;
@end

typedef void (^MOSAICGuestTerminationHandler)(MOSAICGuestLaunchResult* result);

/// Launches a guest bundle without any debugger: extracts the Mach-O from the
/// AOT image, converts it to a signed dylib (with the host's certificate) and
/// starts it inside a generation-bound AOT runner slot. Executes synchronously
/// until launch acceptance or an immediate terminal result. `outputHandler`
/// is invoked on an arbitrary queue with stdout/stderr lines.
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchGuest(
    NSString* bundlePath, NSArray<NSString*>* arguments,
    void (^_Nullable outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler _Nullable terminationHandler);

/// Variant used by subsystems that need explicit runner capabilities. Options
/// are transport metadata owned by Mosaic (for example a real PTY request),
/// never guest-controlled environment variables.
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchGuestWithOptions(
    NSString* bundlePath, NSArray<NSString*>* arguments,
    NSDictionary<NSString*, id>* _Nullable launchOptions,
    void (^_Nullable outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler _Nullable terminationHandler);

/// Requests a controlled process-level stop for the exact generation encoded
/// by `inputKey`. The request is written inside that slot's app-group and the
/// runner publishes an authoritative terminal response before exiting. This is
/// intentionally stronger than closing/minimizing presentation and is used by
/// explicit Close and memory-pressure eviction.
FOUNDATION_EXPORT BOOL MOSAICRequestGuestTermination(
    NSString* inputKey, NSString* _Nullable reason);

/// Routes one normalized event to the active guest input session.
/// High-frequency pointer, scroll and key events use the persistent mmap ring
/// when available; rare control messages and degraded transport failures use
/// the bounded JSONL compatibility channel. Returns NO only when neither path
/// can accept the event.
FOUNDATION_EXPORT BOOL MOSAICSendGuestInputEvent(
    NSString* inputKey, NSDictionary<NSString*, id>* event);

NS_ASSUME_NONNULL_END
