/*
 * Mosaic — per-application library management settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: application list and per-app maintenance entry point for Settings.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Settings > Library. Shows every imported application as one row and opens
/// a dedicated maintenance page for AOT, cache, app data and uninstall actions.
@interface MosaicLibrarySettingsController : UITableViewController
@end

NS_ASSUME_NONNULL_END
