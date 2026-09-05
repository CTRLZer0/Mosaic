/*
 * Mosaic — shared visual design tokens.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicAppleDesignTokens.h"

NS_ASSUME_NONNULL_BEGIN

CGFloat MOSAICAppleSpacingXS(void) { return 4.0; }
CGFloat MOSAICAppleSpacingS(void) { return 8.0; }
CGFloat MOSAICAppleSpacingM(void) { return 12.0; }
CGFloat MOSAICAppleSpacingL(void) { return 16.0; }
CGFloat MOSAICAppleSpacingXL(void) { return 24.0; }

CGFloat MOSAICAppleRadiusCompact(void) { return 8.0; }
CGFloat MOSAICAppleRadiusControl(void) { return 10.0; }
CGFloat MOSAICAppleRadiusSurface(void) { return 16.0; }
CGFloat MOSAICAppleRadiusWindow(void) { return 18.0; }
CGFloat MOSAICAppleRadiusDock(void) { return 24.0; }

CGFloat MOSAICAppleAppIconCornerRadius(CGFloat iconSize) {
    return MAX(6.0, floor(iconSize * 0.2237));
}

CGFloat MOSAICAppleSettingsRowHeight(void) { return 46.0; }
CGSize MOSAICAppleSettingsIconTileSize(void) { return CGSizeMake(26.0, 26.0); }
CGFloat MOSAICAppleSettingsIconSymbolSize(void) { return 15.0; }
CGFloat MOSAICAppleCompactControlScale(void) { return 0.88; }
UIFont* MOSAICAppleFontBody(void) {
    return [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
}

UIFont* MOSAICAppleFontDetail(void) {
    return [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
}

UIFont* MOSAICAppleFontChromeTitle(void) {
    return [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
}

UIFont* MOSAICAppleFontDesktopLabel(void) {
    return [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
}

UIFont* MOSAICAppleFontHeroTitle(void) {
    return [UIFont systemFontOfSize:27.0 weight:UIFontWeightBold];
}

NSTimeInterval MOSAICAppleDuration(MOSAICAppleMotionDuration duration) {
    switch (duration) {
        case MOSAICAppleMotionDurationPress: return 0.12;
        case MOSAICAppleMotionDurationEmphasized: return 0.28;
        case MOSAICAppleMotionDurationStandard:
        default: return 0.22;
    }
}
void MOSAICAppleApplyContinuousCorner(CALayer* layer, CGFloat radius) {
    if (layer == nil) return;
    layer.cornerRadius = radius;
    layer.cornerCurve = kCACornerCurveContinuous;
}

void MOSAICAppleApplyShadow(CALayer* layer, MOSAICAppleShadowElevation elevation) {
    if (layer == nil) return;
    layer.shadowColor = UIColor.blackColor.CGColor;
    switch (elevation) {
        case MOSAICAppleShadowElevationIcon:
            layer.shadowOpacity = 0.18;
            layer.shadowRadius = 7.0;
            layer.shadowOffset = CGSizeMake(0.0, 3.0);
            break;
        case MOSAICAppleShadowElevationFloating:
            layer.shadowOpacity = 0.20;
            layer.shadowRadius = 20.0;
            layer.shadowOffset = CGSizeMake(0.0, 9.0);
            break;
        case MOSAICAppleShadowElevationWindow:
            layer.shadowOpacity = 0.24;
            layer.shadowRadius = 24.0;
            layer.shadowOffset = CGSizeMake(0.0, 12.0);
            break;
        case MOSAICAppleShadowElevationNone:
        default:
            layer.shadowOpacity = 0.0;
            layer.shadowRadius = 0.0;
            layer.shadowOffset = CGSizeZero;
            break;
    }
}

NS_ASSUME_NONNULL_END
