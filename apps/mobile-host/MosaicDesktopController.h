/*
 * Mosaic — iPadOS desktop shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: wallpaper, desktop chrome, application dock and library workspace host.
 * Changelog:
 * - 2026-08-28: initial desktop-oriented mobile shell.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Primary iPadOS surface. The controller is intentionally a presenter: guest
/// lifecycle/window state remains owned by the runtime and WorkspaceManager.
@interface MosaicDesktopController : UIViewController

- (void)importExternalURLs:(NSArray<NSURL*>*)urls;
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath;
- (BOOL)handleMosaicLaunchURL:(NSURL*)url;

@end

NS_ASSUME_NONNULL_END
