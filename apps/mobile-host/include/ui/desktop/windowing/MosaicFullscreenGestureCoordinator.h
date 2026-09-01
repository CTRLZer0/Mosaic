/*
 * Mosaic — fullscreen presentation-page gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level presentation paging and fullscreen-app gestures.
 * Changelog:
 * - 2026-09-01: restore Desktop <-> fullscreen page navigation without changing Spaces.
 * - 2026-08-31: add one-finger left/right edge switching between fullscreen apps.
 * - 2026-08-28: add vertical Mission Control/show-desktop routing.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs a three-finger pan plus one-finger left/right edge pans. Horizontal
/// three-finger motion pages between the live Desktop and fullscreen guest
/// presentations while remaining on the same Mosaic Space. Edge motion keeps
/// the direct fullscreen-app fast path. Vertical three-finger gestures are
/// delegated to Mission Control/show-desktop policy.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

/// Called with +1 for an upward three-finger gesture and -1 for downward.
/// The desktop experience maps those directions to Mission Control and Show
/// Desktop without making this low-level recognizer own workspace state.
@property(nonatomic, copy, nullable) void (^verticalGestureHandler)(NSInteger direction);

@end

NS_ASSUME_NONNULL_END
