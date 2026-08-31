/*
 * Mosaic — responsive settings pages.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICResponsiveSettingsMode) {
    MOSAICResponsiveSettingsModeGeneral = 0,
    MOSAICResponsiveSettingsModeExecution,
    MOSAICResponsiveSettingsModeCompatibility,
    MOSAICResponsiveSettingsModeDeveloper,
};

@interface MosaicResponsiveSettingsController : UITableViewController
- (instancetype)initWithMode:(MOSAICResponsiveSettingsMode)mode;
@end

NS_ASSUME_NONNULL_END
