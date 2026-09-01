/*
 * Mosaic — fullscreen/workspace gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level fullscreen-app switching (edge swipe and three-finger
 *         pan) plus vertical overview gestures.
 * Changelog:
 * - 2026-08-31: switch fullscreen apps with a one-finger left/right edge swipe.
 * - 2026-08-31: prohibit horizontal gestures from changing desktops.
 * - 2026-08-29: expose horizontal workspace paging for dedicated fullscreen spaces.
 * - 2026-08-28: add vertical Mission Control/show-desktop routing.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs a three-finger pan plus one-finger left/right edge pans. Horizontal
/// gestures switch among fullscreen applications without changing desktops.
/// Vertical three-finger gestures are delegated to Mission Control/show-desktop
/// policy. Guest input receives cancellation only after the desktop recognizer
/// has won.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

/// Called with +1 for an upward three-finger gesture and -1 for downward.
/// The desktop experience maps those directions to Mission Control and Show
/// Desktop without making this low-level recognizer own workspace state.
@property(nonatomic, copy, nullable) void (^verticalGestureHandler)(NSInteger direction);

@end

NS_ASSUME_NONNULL_END
