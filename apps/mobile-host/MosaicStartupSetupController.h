/*
 * Mosaic — first-run bootstrap controller.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Mandatory first-run curl/toolchain bootstrap presentation.
 * Changelog: 2026-08-29 — initial controller.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStartupSetupController : UIViewController
@property(nonatomic, copy, nullable) void (^completionHandler)(void);
- (void)beginBootstrap;
@end

NS_ASSUME_NONNULL_END
