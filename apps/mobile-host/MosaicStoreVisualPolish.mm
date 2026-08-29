/*
 * Mosaic — Store visual polish.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keep Store acquisition pills legible and tighten screenshot carousel spacing.
 * Changelog:
 * - 2026-08-29: normalize list acquisition styling and reduce screenshot gaps.
 */
#import <UIKit/UIKit.h>
#import <objc/runtime.h>

#import "MosaicStoreAppDetailController.h"

NS_ASSUME_NONNULL_BEGIN

// MosaicStoreAppCell is intentionally private to MosaicStoreController.mm.
// Forward-declare the runtime class here so presentation fixes stay isolated
// from Store networking/data-source code.
@interface MosaicStoreAppCell : UICollectionViewCell
@end

@interface MosaicStoreAppCell (MosaicStoreVisualPolish)
- (instancetype)mosaic_polishedInitWithFrame:(CGRect)frame;
@end

@implementation MosaicStoreAppCell (MosaicStoreVisualPolish)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(initWithFrame:));
        Method replacement = class_getInstanceMethod(self, @selector(mosaic_polishedInitWithFrame:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (instancetype)mosaic_polishedInitWithFrame:(CGRect)frame {
    // After swizzling this invokes MosaicStoreAppCell's original initializer.
    id cell = [self mosaic_polishedInitWithFrame:frame];
    if (cell == nil) return nil;

    UILabel* priceLabel = nil;
    @try {
        id candidate = [cell valueForKey:@"priceLabel"];
        if ([candidate isKindOfClass:UILabel.class]) priceLabel = candidate;
    } @catch (__unused NSException* exception) {
    }

    if (priceLabel != nil) {
        // The discovery grid used tintColor for both foreground semantics and
        // system fill inheritance on some appearances, which could render the
        // entire acquisition pill blue. Match the compact App Store treatment:
        // blue text on a neutral adaptive pill, while the detail page retains
        // its intentionally prominent filled acquisition button.
        priceLabel.textColor = UIColor.systemBlueColor;
        priceLabel.backgroundColor = UIColor.systemGray5Color;
        priceLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
        priceLabel.layer.cornerRadius = 13.0;
        priceLabel.layer.cornerCurve = kCACornerCurveContinuous;
        priceLabel.layer.masksToBounds = YES;
    }
    return cell;
}

@end

@interface MosaicStoreAppDetailController (MosaicStoreVisualPolish)
- (UIView*)screenshotsView:(NSArray<NSString*>*)urls;
- (UIView*)mosaic_polishedScreenshotsView:(NSArray<NSString*>*)urls;
@end

@implementation MosaicStoreAppDetailController (MosaicStoreVisualPolish)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(screenshotsView:));
        Method replacement = class_getInstanceMethod(self, @selector(mosaic_polishedScreenshotsView:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (UIView*)mosaic_polishedScreenshotsView:(NSArray<NSString*>*)urls {
    // Preserve the existing carousel, image loading and full-screen viewer;
    // only remove the exaggerated dead space between adjacent screenshots.
    UIView* view = [self mosaic_polishedScreenshotsView:urls];
    if (![view isKindOfClass:UIScrollView.class]) return view;

    UIScrollView* scrollView = (UIScrollView*)view;
    scrollView.contentInset = UIEdgeInsetsZero;
    scrollView.scrollIndicatorInsets = UIEdgeInsetsZero;

    for (UIView* subview in scrollView.subviews) {
        if (![subview isKindOfClass:UIStackView.class]) continue;
        UIStackView* row = (UIStackView*)subview;
        if (row.axis != UILayoutConstraintAxisHorizontal) continue;
        row.spacing = 4.0;
        row.layoutMargins = UIEdgeInsetsZero;
        row.layoutMarginsRelativeArrangement = NO;
    }
    return view;
}

@end

NS_ASSUME_NONNULL_END
