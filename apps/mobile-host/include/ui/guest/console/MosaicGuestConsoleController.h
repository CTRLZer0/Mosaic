/*
 * Mosaic — guest console/presentation controller.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: launches one guest and presents its framebuffer, input and host bridges.
 * Changelog:
 * - 2026-08-29: expose authoritative post-running termination separately from launch acceptance.
 * - 2026-08-29: expose presentation snapshot for visual workspace switchers.
 * - 2026-08-29: expose normalized remote-input entry points for external-display controllers.
 * - 2026-08-28: expose bounded AppKit main-menu snapshot/action bridge.
 */
#import <UIKit/UIKit.h>

#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

/// Full-screen console that runs a guest bundle and streams its stdout/stderr
/// live. The desktop shell may embed this controller inside reusable Mosaic
/// windows; guest execution always remains owned by the launch/session layer.
@interface MosaicGuestConsoleController : UIViewController

- (instancetype)initWithBundlePath:(NSString*)bundlePath
                          appName:(NSString*)appName
                       appVersion:(nullable NSString*)appVersion
                 bundleIdentifier:(nullable NSString*)bundleIdentifier;

/// Optional guest argv appended after argv[0]. Absolute VFS paths are also
/// exposed to AppKit as launch-document requests so document-based apps can
/// open projects/files directly from Mosaic storage.
@property(nonatomic, copy) NSArray<NSString*>* launchArguments;

/// Called on the main queue with each ordinary guest output line.
@property(nonatomic, copy, nullable) void (^outputHandler)(NSString* line);

/// Called on the main queue with the initial launch outcome. `remainsRunning`
/// may be YES; in that case this callback means the isolated runner accepted
/// the guest and presentation can continue, not that the process terminated.
@property(nonatomic, copy, nullable) void (^completionHandler)(MOSAICGuestLaunchResult*);

/// Called on the main queue when a launch that previously returned
/// `remainsRunning=YES` reaches an authoritative terminal response. Presenters
/// use this to remove stale windows/surfaces and release focus ownership. It is
/// intentionally distinct from completionHandler so launch acceptance and
/// process death cannot be conflated.
@property(nonatomic, copy, nullable) void (^terminationHandler)(MOSAICGuestLaunchResult*);

/// Low-frequency visual snapshot used by Mosaic switchers/overview surfaces.
/// Metal guests are copied directly from their IOSurface; non-Metal states may
/// fall back to the controller hierarchy. This is not part of the render loop.
- (nullable UIImage*)snapshotGuestPresentation;

/// Requests the guest's current NSApplication mainMenu. Completion is invoked
/// on the main queue with the bounded serialized item array when available.
- (void)requestGuestMenuSnapshot:(void (^)(NSArray<NSDictionary*>* items))completion;
/// Sends one root-to-leaf menu-item index path back through the same guest input
/// transport used by keyboard/pointer events.
- (void)performGuestMenuCommandPath:(NSArray<NSNumber*>*)path;

/// External-display controllers use normalized coordinates so the phone never
/// needs to know the guest framebuffer's current letterboxed UIKit geometry.
/// `normalizedPoint` is clamped to [0, 1] in each axis.
- (void)sendRemotePointerPhase:(NSString*)phase
                normalizedPoint:(CGPoint)normalizedPoint
                         buttons:(NSUInteger)buttons
                          button:(NSInteger)button;
- (void)sendRemoteScrollAtNormalizedPoint:(CGPoint)normalizedPoint
                                   deltaX:(CGFloat)deltaX
                                   deltaY:(CGFloat)deltaY;
- (void)sendRemoteKeyPhase:(NSString*)phase
                   keyCode:(NSUInteger)keyCode
                characters:(NSString*)characters
                 modifiers:(NSUInteger)modifiers
                  isRepeat:(BOOL)isRepeat;

@end

NS_ASSUME_NONNULL_END
