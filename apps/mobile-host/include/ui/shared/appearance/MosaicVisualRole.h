/*
 * Mosaic — semantic visual-role metadata for presentation styles.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Visual roles describe meaning, never geometry or behavior. Presentation
/// styles may use them to recolor/retype/redecorate the shared UIKit tree.
@interface UIView (MosaicVisualRole)
@property(nonatomic, copy, nullable) NSString* mosaicVisualRole;
@property(nonatomic, copy, nullable) NSDictionary<NSString*, id>* mosaicVisualMetadata;
@end

FOUNDATION_EXPORT NSString* const MosaicVisualRoleDesktopWallpaper;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleWindow;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleWindowSurface;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleWindowTitleBar;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleWindowContent;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleWindowChromeControl;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleAppIcon;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleDock;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleDockSurface;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleDockSystemControl;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleDockIndicator;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleLibraryCell;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleLibrarySectionHeader;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsSidebar;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsDetail;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsHero;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsHeroIcon;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsSearchField;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSettingsRow;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStoreCard;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStoreSectionHeader;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStorePriceAction;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStoreReviewCard;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStoreScreenshot;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleStoreMetricStrip;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleTechnicalField;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleTechnicalRule;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleTechnicalListRow;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleModalSurface;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleOverlayBackground;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSwitcherCard;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleContentPreview;

FOUNDATION_EXPORT NSString* const MosaicVisualRoleDisplayTitle;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleEditorialText;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSpecLabel;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSpecValue;
FOUNDATION_EXPORT NSString* const MosaicVisualRolePrimaryAction;
FOUNDATION_EXPORT NSString* const MosaicVisualRoleSecondaryAction;

NS_ASSUME_NONNULL_END
