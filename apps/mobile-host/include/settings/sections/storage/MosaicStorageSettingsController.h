/*
 * Mosaic — aggregate storage settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: global storage metrics and AOT-cache maintenance. The Library enum
 * value remains as a compatibility route and forwards to the dedicated
 * MosaicLibrarySettingsController.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICStorageSettingsMode) {
    MOSAICStorageSettingsModeLibrary = 0,
    MOSAICStorageSettingsModeStorage,
};

@interface MosaicStorageSettingsController : UITableViewController
- (instancetype)initWithMode:(MOSAICStorageSettingsMode)mode;
@end

NS_ASSUME_NONNULL_END
