/*
 * Mosaic — catalog source management controller.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Shared, polished source-management surface for onboarding and Settings.
 * Changelog:
 * - 2026-08-29: initial reusable source manager and source editor.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicSourceManagementController : UITableViewController
@property(nonatomic, copy, nullable) void (^completionHandler)(void);
- (instancetype)initWithOnboardingMode:(BOOL)onboardingMode;
@end

NS_ASSUME_NONNULL_END
