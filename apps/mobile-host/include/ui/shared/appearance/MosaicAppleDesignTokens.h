/*
 * Mosaic — shared visual design tokens.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICAppleShadowElevation) {
    MOSAICAppleShadowElevationNone = 0,
    MOSAICAppleShadowElevationIcon,
    MOSAICAppleShadowElevationFloating,
    MOSAICAppleShadowElevationWindow,
};

typedef NS_ENUM(NSInteger, MOSAICAppleMotionDuration) {
    MOSAICAppleMotionDurationPress = 0,
    MOSAICAppleMotionDurationStandard,
    MOSAICAppleMotionDurationEmphasized,
};

FOUNDATION_EXPORT CGFloat MOSAICAppleSpacingXS(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleSpacingS(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleSpacingM(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleSpacingL(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleSpacingXL(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleRadiusCompact(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleRadiusControl(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleRadiusSurface(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleRadiusWindow(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleRadiusDock(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleAppIconCornerRadius(CGFloat iconSize);

FOUNDATION_EXPORT CGFloat MOSAICAppleSettingsRowHeight(void);
FOUNDATION_EXPORT CGSize MOSAICAppleSettingsIconTileSize(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleSettingsIconSymbolSize(void);
FOUNDATION_EXPORT CGFloat MOSAICAppleCompactControlScale(void);

FOUNDATION_EXPORT UIFont* MOSAICAppleFontBody(void);
FOUNDATION_EXPORT UIFont* MOSAICAppleFontDetail(void);
FOUNDATION_EXPORT UIFont* MOSAICAppleFontChromeTitle(void);
FOUNDATION_EXPORT UIFont* MOSAICAppleFontDesktopLabel(void);
FOUNDATION_EXPORT UIFont* MOSAICAppleFontHeroTitle(void);

FOUNDATION_EXPORT NSTimeInterval MOSAICAppleDuration(MOSAICAppleMotionDuration duration);
FOUNDATION_EXPORT void MOSAICAppleApplyShadow(CALayer* layer, MOSAICAppleShadowElevation elevation);
FOUNDATION_EXPORT void MOSAICAppleApplyContinuousCorner(CALayer* layer, CGFloat radius);

NS_ASSUME_NONNULL_END
