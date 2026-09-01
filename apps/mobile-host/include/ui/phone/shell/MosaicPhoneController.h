/*
 * Mosaic — iPhone mobile shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: compact mobile presentation for Mosaic runtime and system apps.
 * Changelog:
 * - 2026-08-29: initial fullscreen stage/home/switcher architecture.
 */
#import <UIKit/UIKit.h>

#import "MosaicMobileHostController.h"

NS_ASSUME_NONNULL_BEGIN

/// iPhone-specific presentation shell. Runtime, VFS, launch preparation and
/// security policy are shared with iPad; only navigation/presentation differs.
@interface MosaicPhoneController : UIViewController <MosaicMobileHostController>
@end

NS_ASSUME_NONNULL_END
