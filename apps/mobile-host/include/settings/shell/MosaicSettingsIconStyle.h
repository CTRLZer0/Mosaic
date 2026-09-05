/*
 * Mosaic — shared Settings icon style contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICSettingsIconStyle) {
    MOSAICSettingsIconStyleColorful = 0,
    MOSAICSettingsIconStyleMinimal,
    MOSAICSettingsIconStyleSystem,
};

FOUNDATION_EXPORT NSString* const MOSAICSettingsIconStyleDefaultsKey;
FOUNDATION_EXPORT NSNotificationName const MOSAICSettingsIconStyleDidChangeNotification;

FOUNDATION_EXPORT MOSAICSettingsIconStyle MOSAICCurrentSettingsIconStyle(void);
FOUNDATION_EXPORT NSString* MOSAICSettingsIconStyleDisplayName(MOSAICSettingsIconStyle style);
FOUNDATION_EXPORT UIImage* _Nullable MOSAICSettingsStyledIcon(NSString* symbolName,
                                                              UIColor* accentColor,
                                                              CGSize size,
                                                              CGFloat symbolMaxDimension);
FOUNDATION_EXPORT UIImage* _Nullable MOSAICSettingsBrandIcon(NSString* brandName,
                                                             NSString* fallbackSymbolName,
                                                             UIColor* fallbackColor,
                                                             CGSize size,
                                                             CGFloat symbolMaxDimension);

NS_ASSUME_NONNULL_END
