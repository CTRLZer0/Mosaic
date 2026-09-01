/*
 * Mosaic — fullscreen/workspace gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level workspace paging with three fingers, fullscreen-app
 *         switching from screen edges, and vertical overview gestures.
 * Changelog:
 * - 2026-09-01: restore horizontal three-finger workspace paging for dedicated fullscreen Spaces.
 * - 2026-08-31: switch fullscreen apps with a one-finger left/right edge swipe.
 * - 2026-08-31: prohibit horizontal gestures from changing desktops.
 * - 2026-08-29: expose horizontal workspace paging for dedicated fullscreen spaces.
 * - 2026-08-28: add vertical Mission Control/show-desktop routing.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs a three-finger pan plus one-finger left/right edge pans. Horizontal
/// three-finger gestures are delegated to workspace paging so the desktop and
/// dedicated fullscreen Spaces remain reachable from each other. Edge gestures
/// retain the low-latency fullscreen-app switcher. Vertical three-finger
/// gestures are delegated to Mission Control/show-desktop policy.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

/// Called with +1 for a leftward three-finger gesture (next Space) and -1 for
/// a rightward gesture (previous Space). Workspace policy owns wrapping,
/// visibility and animation; this recognizer only resolves gesture intent.
@property(nonatomic, copy, nullable) void (^horizontalGestureHandler)(NSInteger direction);

/// Called with +1 for an upward three-finger gesture and -1 for downward.
/// The desktop experience maps those directions to Mission Control and Show
/// Desktop without making this low-level recognizer own workspace state.
@property(nonatomic, copy, nullable) void (^verticalGestureHandler)(NSInteger direction);

@end

NS_ASSUME_NONNULL_END
