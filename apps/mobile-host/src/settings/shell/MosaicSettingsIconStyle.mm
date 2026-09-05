/*
 * Mosaic — shared Settings icon rendering policy.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicSettingsIconStyle.h"
#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicVisualRole.h"

NS_ASSUME_NONNULL_BEGIN

NSString* const MOSAICSettingsIconStyleDefaultsKey = @"MOSAICSettingsIconStyle";
NSNotificationName const MOSAICSettingsIconStyleDidChangeNotification =
    @"dev.mosaic.settings.icon-style-changed";

MOSAICSettingsIconStyle MOSAICCurrentSettingsIconStyle(void) {
    NSInteger value = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICSettingsIconStyleDefaultsKey];
    if (value < MOSAICSettingsIconStyleColorful || value > MOSAICSettingsIconStyleSystem)
        return MOSAICSettingsIconStyleColorful;
    return (MOSAICSettingsIconStyle)value;
}

NSString* MOSAICSettingsIconStyleDisplayName(MOSAICSettingsIconStyle style) {
    switch (style) {
        case MOSAICSettingsIconStyleMinimal:
            return MOSAICL(@"settings.icon_style.minimal");
        case MOSAICSettingsIconStyleSystem:
            return MOSAICL(@"settings.icon_style.system");
        case MOSAICSettingsIconStyleColorful:
        default:
            return MOSAICL(@"settings.icon_style.colorful");
    }
}
static UIImage* MOSAICDrawSymbol(NSString* symbolName, UIColor* color,
                                 CGSize size, CGFloat maxDimension) {
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:size];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        UIImageSymbolConfiguration* cfg = [UIImageSymbolConfiguration
            configurationWithPointSize:maxDimension weight:UIImageSymbolWeightSemibold];
        UIImage* symbol = [[[UIImage systemImageNamed:symbolName]
            imageByApplyingSymbolConfiguration:cfg]
            imageWithTintColor:color renderingMode:UIImageRenderingModeAlwaysOriginal];
        if (symbol == nil) return;
        CGSize d = symbol.size;
        CGFloat fit = MIN(maxDimension / MAX(d.width, 1.0),
                          maxDimension / MAX(d.height, 1.0));
        CGSize fitted = CGSizeMake(d.width * fit, d.height * fit);
        [symbol drawInRect:CGRectMake((size.width - fitted.width) * 0.5,
                                      (size.height - fitted.height) * 0.5,
                                      fitted.width, fitted.height)];
    }];
}

UIImage* _Nullable MOSAICSettingsStyledIcon(NSString* symbolName, UIColor* accentColor,
                                             CGSize size, CGFloat symbolMaxDimension) {
    id<MosaicPresentationThemeProvider> provider = MosaicPresentationThemeRegistry.sharedRegistry.activeProvider;
    if ([provider respondsToSelector:@selector(imageForSystemSymbol:visualRole:accentColor:size:symbolMaxDimension:)]) {
        UIImage* themed = [provider imageForSystemSymbol:symbolName
                                              visualRole:MosaicVisualRoleSettingsRow
                                             accentColor:accentColor
                                                    size:size
                                      symbolMaxDimension:symbolMaxDimension];
        if (themed != nil) return themed;
    }
    MOSAICSettingsIconStyle style = MOSAICCurrentSettingsIconStyle();
    if (style == MOSAICSettingsIconStyleMinimal) {
        UIColor* color = [UIColor.secondaryLabelColor
            resolvedColorWithTraitCollection:UITraitCollection.currentTraitCollection];
        return MOSAICDrawSymbol(symbolName, color, size, symbolMaxDimension);
    }
    if (style == MOSAICSettingsIconStyleSystem) {
        UIColor* color = [accentColor
            resolvedColorWithTraitCollection:UITraitCollection.currentTraitCollection];
        return MOSAICDrawSymbol(symbolName, color, size, symbolMaxDimension);
    }

    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:size];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        CGFloat inset = size.width <= 30.0 ? 0.5 : 0.75;
        CGFloat radius = MOSAICAppleAppIconCornerRadius(MIN(size.width, size.height));
        CGRect bounds = CGRectInset(CGRectMake(0.0, 0.0, size.width, size.height), inset, inset);
        UIBezierPath* tile = [UIBezierPath bezierPathWithRoundedRect:bounds cornerRadius:radius];
        [[accentColor resolvedColorWithTraitCollection:UITraitCollection.currentTraitCollection] setFill];
        [tile fill];
        [[UIColor colorWithWhite:1.0 alpha:0.18] setStroke];
        tile.lineWidth = size.width <= 30.0 ? 0.75 : 1.0;
        [tile stroke];
        UIImageSymbolConfiguration* cfg = [UIImageSymbolConfiguration
            configurationWithPointSize:symbolMaxDimension weight:UIImageSymbolWeightSemibold];
        UIImage* symbol = [[[UIImage systemImageNamed:symbolName]
            imageByApplyingSymbolConfiguration:cfg]
            imageWithTintColor:UIColor.whiteColor renderingMode:UIImageRenderingModeAlwaysOriginal];
        if (symbol == nil) return;
        CGSize d = symbol.size;
        CGFloat fit = MIN(symbolMaxDimension / MAX(d.width, 1.0),
                          symbolMaxDimension / MAX(d.height, 1.0));
        CGSize fitted = CGSizeMake(d.width * fit, d.height * fit);
        [symbol drawInRect:CGRectMake((size.width - fitted.width) * 0.5,
                                      (size.height - fitted.height) * 0.5,
                                      fitted.width, fitted.height)];
    }];
}

static NSString* MOSAICBrandResourceName(NSString* brandName) {
    NSString* name = brandName.lowercaseString;
    if ([name isEqualToString:@"opengl"]) return @"settings-brand-opengl";
    if ([name isEqualToString:@"vulkan"]) return @"settings-brand-vulkan";
    if ([name isEqualToString:@"patreon"]) return @"settings-brand-patreon";
    return @"";
}
UIImage* _Nullable MOSAICSettingsBrandIcon(NSString* brandName,
                                            NSString* fallbackSymbolName,
                                            UIColor* fallbackColor,
                                            CGSize size,
                                            CGFloat symbolMaxDimension) {
    NSString* resourceName = MOSAICBrandResourceName(brandName);
    UIImage* source = resourceName.length > 0 ? [UIImage imageNamed:resourceName] : nil;
    if (source == nil) {
        return MOSAICSettingsStyledIcon(fallbackSymbolName, fallbackColor,
                                        size, symbolMaxDimension);
    }

    MOSAICSettingsIconStyle style = MOSAICCurrentSettingsIconStyle();
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:size];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        CGFloat maxDimension = MIN(size.width, size.height) * 0.76;
        CGSize d = source.size;
        CGFloat fit = MIN(maxDimension / MAX(d.width, 1.0), maxDimension / MAX(d.height, 1.0));
        CGSize fitted = CGSizeMake(d.width * fit, d.height * fit);
        CGRect target = CGRectMake((size.width - fitted.width) * 0.5,
                                   (size.height - fitted.height) * 0.5,
                                   fitted.width, fitted.height);
        if (style == MOSAICSettingsIconStyleMinimal) {
            UIImage* templated = [source imageWithRenderingMode:UIImageRenderingModeAlwaysTemplate];
            UIColor* tint = [UIColor.secondaryLabelColor
                resolvedColorWithTraitCollection:UITraitCollection.currentTraitCollection];
            [tint setFill];
            UIRectFill(target);
            [templated drawInRect:target blendMode:kCGBlendModeDestinationIn alpha:1.0];
        } else {
            [source drawInRect:target];
        }
    }];
}

NS_ASSUME_NONNULL_END
