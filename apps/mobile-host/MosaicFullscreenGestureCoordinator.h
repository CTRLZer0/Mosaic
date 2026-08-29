/*
 * Mosaic — fullscreen/workspace gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level three-finger app switching and workspace gestures.
 * Changelog:
 * - 2026-08-29: expose horizontal workspace paging for dedicated fullscreen spaces.
 * - 2026-08-28: add vertical Mission Control/show-desktop routing.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs one desktop-level three-finger pan recognizer. Horizontal gestures
/// may be routed to workspace policy so fullscreen applications can live in
/// dedicated Spaces instead of overlapping the desktop. Vertical gestures are
/// delegated to Mission Control/show-desktop policy. Guest input receives
/// cancellation only after the desktop recognizer has won.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

/// Called with +1 for a leftward three-finger gesture (next Space) and -1 for
/// a rightward gesture (previous Space). When supplied, workspace paging takes
/// precedence over the legacy same-Space fullscreen-window switcher.
@property(nonatomic, copy, nullable) void (^horizontalGestureHandler)(NSInteger direction);

/// Called with +1 for an upward three-finger gesture and -1 for downward.
/// The desktop experience maps those directions to Mission Control and Show
/// Desktop without making this low-level recognizer own workspace state.
@property(nonatomic, copy, nullable) void (^verticalGestureHandler)(NSInteger direction);

@end

NS_ASSUME_NONNULL_END