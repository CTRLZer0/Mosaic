/*
 * Mosaic — fullscreen gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-level three-finger switching between fullscreen guest apps.
 * Changelog:
 * - 2026-08-28: initial interactive horizontal app switching gesture.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs one desktop-level three-finger horizontal pan gesture. The
/// coordinator only considers visible, zoomed guest MosaicDesktopWindowView
/// instances, so Library/windowed surfaces and guest input policy remain
/// independent from fullscreen application switching.
@interface MosaicFullscreenGestureCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

@end

NS_ASSUME_NONNULL_END
