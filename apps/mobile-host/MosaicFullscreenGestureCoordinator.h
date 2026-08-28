/*
 * Mosaic — fullscreen/workspace gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level three-finger app switching and workspace gestures.
 * Changelog:
 * - 2026-08-28: add vertical Mission Control/show-desktop routing.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs one desktop-level three-finger pan recognizer. Horizontal gestures
/// page between visible fullscreen guest applications; vertical gestures are
/// delegated to workspace policy (Mission Control/show desktop). Guest input
/// receives cancellation only after the desktop recognizer has won.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

/// Called with +1 for an upward three-finger gesture and -1 for downward.
/// The desktop experience maps those directions to Mission Control and Show
/// Desktop without making this low-level recognizer own workspace state.
@property(nonatomic, copy, nullable) void (^verticalGestureHandler)(NSInteger direction);

@end

NS_ASSUME_NONNULL_END