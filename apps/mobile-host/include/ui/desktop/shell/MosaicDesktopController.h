/*
 * Mosaic — iPadOS desktop shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: wallpaper, desktop chrome, application dock and library workspace host.
 * Changelog:
 * - 2026-08-29: conform to the shared mobile host routing contract.
 * - 2026-08-28: initial desktop-oriented mobile shell.
 */
#import <UIKit/UIKit.h>

#import "MosaicMobileHostController.h"

NS_ASSUME_NONNULL_BEGIN

/// Primary iPadOS surface. The controller is intentionally a presenter: guest
/// lifecycle/window state remains owned by the runtime and WorkspaceManager.
@interface MosaicDesktopController : UIViewController <MosaicMobileHostController>

/// Opens one persistent Mosaic VFS document with an imported guest application.
/// The path remains virtual (for example /Files/App/MyApp.xcodeproj); the runner
/// maps it to the shared VFS backing store and AppKit receives a document-open
/// request after application launch.
- (void)openVirtualDocumentPath:(NSString*)virtualPath
  withApplicationBundleIdentifier:(NSString*)bundleIdentifier;
@end

NS_ASSUME_NONNULL_END
