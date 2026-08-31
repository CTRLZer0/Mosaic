/*
 * Mosaic — Home Screen shortcut routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicGridController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGridController (ShortcutRouting)

/// Adds the dedicated shortcut manager button after the grid has constructed
/// its own navigation items. No method swizzling or private UIKit APIs are used.
- (void)installMosaicShortcutNavigationItem;

/// Handles mosaic://launch/<library-entry-id>. Returns YES only when the URL is
/// a valid Mosaic launch route and refers to an installed library entry.
- (BOOL)handleMosaicLaunchURL:(NSURL*)url;

@end

NS_ASSUME_NONNULL_END
