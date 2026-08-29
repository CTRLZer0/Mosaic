/*
 * Mosaic — first-run toolchain onboarding controller.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Data-driven optional runtime/toolchain selection during onboarding.
 * Changelog: 2026-08-29 — selectable, skippable package setup.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICToolchainOnboardingCompletedKey;

@interface MosaicStartupSetupController : UIViewController
@property(nonatomic, copy, nullable) void (^completionHandler)(void);
+ (BOOL)shouldPresentOnboarding;
@end

NS_ASSUME_NONNULL_END
