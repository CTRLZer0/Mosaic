/*
 * Mosaic — macOS-style desktop window presentation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native-looking traffic lights and chrome suppression for dedicated
 *         fullscreen Spaces without changing window/process ownership.
 * Changelog:
 * - 2026-08-29: add macOS traffic-light visuals and fullscreen chrome mode.
 */
#import "MosaicDesktopWindowView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicTrafficGlyphKey = &kMosaicTrafficGlyphKey;
static const void* kMosaicFullscreenHeightConstraintKey = &kMosaicFullscreenHeightConstraintKey;

static UIColor* MOSAICTrafficRed(void) {
    return [UIColor colorWithRed:1.0 green:0.373 blue:0.341 alpha:1.0];
}

static UIColor* MOSAICTrafficYellow(void) {
    return [UIColor colorWithRed:1.0 green:0.737 blue:0.180 alpha:1.0];
}

static UIColor* MOSAICTrafficGreen(void) {
    return [UIColor colorWithRed:0.157 green:0.784 blue:0.251 alpha:1.0];
}

static id _Nullable MOSAICSafeValueForKey(id object, NSString* key) {
    @try {
        return [object valueForKey:key];
    } @catch (__unused NSException* exception) {
        return nil;
    }
}

@interface MosaicDesktopWindowView (MacChromePrivate)
- (instancetype)mosaic_macInitWithTitle:(NSString*)title icon:(UIImage* _Nullable)icon;
- (void)mosaic_styleTrafficLightButton:(UIButton*)button
                                  color:(UIColor*)color
                                 symbol:(NSString*)symbol
                                xOffset:(CGFloat)xOffset;
- (void)mosaic_trafficTouchDown:(UIButton*)sender;
- (void)mosaic_trafficTouchUp:(UIButton*)sender;
- (void)mosaic_trafficHover:(UIHoverGestureRecognizer*)gesture;
@end

@implementation MosaicDesktopWindowView (MacChrome)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(initWithTitle:icon:));
        Method replacement = class_getInstanceMethod(self, @selector(mosaic_macInitWithTitle:icon:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (instancetype)mosaic_macInitWithTitle:(NSString*)title icon:(UIImage* _Nullable)icon {
    MosaicDesktopWindowView* window = [self mosaic_macInitWithTitle:title icon:icon];
    if (window == nil) return nil;

    UIButton* closeButton = MOSAICSafeValueForKey(window, @"closeButton");
    UIButton* minimizeButton = MOSAICSafeValueForKey(window, @"minimizeButton");
    UIButton* zoomButton = MOSAICSafeValueForKey(window, @"zoomButton");
    if ([closeButton isKindOfClass:UIButton.class]) {
        [window mosaic_styleTrafficLightButton:closeButton
                                        color:MOSAICTrafficRed()
                                       symbol:@"xmark"
                                      xOffset:5.0];
    }
    if ([minimizeButton isKindOfClass:UIButton.class]) {
        [window mosaic_styleTrafficLightButton:minimizeButton
                                        color:MOSAICTrafficYellow()
                                       symbol:@"minus"
                                      xOffset:0.0];
    }
    if ([zoomButton isKindOfClass:UIButton.class]) {
        [window mosaic_styleTrafficLightButton:zoomButton
                                        color:MOSAICTrafficGreen()
                                       symbol:@"arrow.up.left.and.arrow.down.right"
                                      xOffset:-5.0];
    }
    return window;
}

- (void)mosaic_styleTrafficLightButton:(UIButton*)button
                                  color:(UIColor*)color
                                 symbol:(NSString*)symbol
                                xOffset:(CGFloat)xOffset {
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = nil;
    configuration.contentInsets = NSDirectionalEdgeInsetsZero;
    button.configuration = configuration;
    button.backgroundColor = UIColor.clearColor;
    button.layer.cornerRadius = 0.0;

    UIView* dot = [[UIView alloc] initWithFrame:CGRectZero];
    dot.translatesAutoresizingMaskIntoConstraints = NO;
    dot.userInteractionEnabled = NO;
    dot.backgroundColor = color;
    dot.layer.cornerRadius = 6.0;
    dot.layer.cornerCurve = kCACornerCurveCircular;
    dot.layer.borderWidth = 0.5;
    dot.layer.borderColor = [UIColor colorWithWhite:0.0 alpha:0.16].CGColor;
    [button addSubview:dot];

    UIImageSymbolConfiguration* symbolConfiguration =
        [UIImageSymbolConfiguration configurationWithPointSize:6.2
                                                        weight:UIImageSymbolWeightBold];
    UIImageView* glyph = [[UIImageView alloc]
        initWithImage:[[UIImage systemImageNamed:symbol] imageByApplyingSymbolConfiguration:symbolConfiguration]];
    glyph.translatesAutoresizingMaskIntoConstraints = NO;
    glyph.userInteractionEnabled = NO;
    glyph.tintColor = [UIColor colorWithWhite:0.08 alpha:0.72];
    glyph.contentMode = UIViewContentModeScaleAspectFit;
    glyph.hidden = YES;
    [dot addSubview:glyph];
    objc_setAssociatedObject(button, kMosaicTrafficGlyphKey, glyph,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    [NSLayoutConstraint activateConstraints:@[
        [dot.widthAnchor constraintEqualToConstant:12.0],
        [dot.heightAnchor constraintEqualToConstant:12.0],
        [dot.centerXAnchor constraintEqualToAnchor:button.centerXAnchor constant:xOffset],
        [dot.centerYAnchor constraintEqualToAnchor:button.centerYAnchor],
        [glyph.centerXAnchor constraintEqualToAnchor:dot.centerXAnchor],
        [glyph.centerYAnchor constraintEqualToAnchor:dot.centerYAnchor],
        [glyph.widthAnchor constraintLessThanOrEqualToConstant:7.0],
        [glyph.heightAnchor constraintLessThanOrEqualToConstant:7.0],
    ]];

    [button addTarget:self action:@selector(mosaic_trafficTouchDown:)
     forControlEvents:UIControlEventTouchDown];
    [button addTarget:self action:@selector(mosaic_trafficTouchUp:)
     forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside |
                      UIControlEventTouchCancel | UIControlEventTouchDragExit];
    if (@available(iOS 13.4, *)) {
        UIHoverGestureRecognizer* hover = [[UIHoverGestureRecognizer alloc]
            initWithTarget:self action:@selector(mosaic_trafficHover:)];
        [button addGestureRecognizer:hover];
    }
}

- (void)mosaic_trafficTouchDown:(UIButton*)sender {
    UIImageView* glyph = objc_getAssociatedObject(sender, kMosaicTrafficGlyphKey);
    glyph.hidden = NO;
}

- (void)mosaic_trafficTouchUp:(UIButton*)sender {
    UIImageView* glyph = objc_getAssociatedObject(sender, kMosaicTrafficGlyphKey);
    glyph.hidden = YES;
}

- (void)mosaic_trafficHover:(UIHoverGestureRecognizer*)gesture API_AVAILABLE(ios(13.4)) {
    UIButton* button = [gesture.view isKindOfClass:UIButton.class]
        ? (UIButton*)gesture.view : nil;
    UIImageView* glyph = button != nil
        ? objc_getAssociatedObject(button, kMosaicTrafficGlyphKey) : nil;
    if (glyph == nil) return;
    glyph.hidden = !(gesture.state == UIGestureRecognizerStateBegan ||
                     gesture.state == UIGestureRecognizerStateChanged);
}

- (void)mosaic_setFullscreenPresentation:(BOOL)fullscreen {
    UIVisualEffectView* titleBar = MOSAICSafeValueForKey(self, @"titleBar");
    UIVisualEffectView* materialView = MOSAICSafeValueForKey(self, @"materialView");
    UIImageView* resizeHandle = MOSAICSafeValueForKey(self, @"resizeHandle");

    if ([titleBar isKindOfClass:UIVisualEffectView.class]) {
        NSLayoutConstraint* heightConstraint = objc_getAssociatedObject(
            self, kMosaicFullscreenHeightConstraintKey);
        if (heightConstraint == nil) {
            for (NSLayoutConstraint* constraint in titleBar.constraints) {
                if (constraint.firstItem == titleBar &&
                    constraint.firstAttribute == NSLayoutAttributeHeight &&
                    constraint.secondItem == nil) {
                    heightConstraint = constraint;
                    break;
                }
            }
            if (heightConstraint != nil) {
                objc_setAssociatedObject(self, kMosaicFullscreenHeightConstraintKey,
                                         heightConstraint, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
        }
        if (heightConstraint != nil) heightConstraint.constant = fullscreen ? 0.0 : 40.0;
        titleBar.hidden = fullscreen;
        titleBar.alpha = fullscreen ? 0.0 : 1.0;
    }

    if ([resizeHandle isKindOfClass:UIImageView.class]) resizeHandle.hidden = fullscreen;
    self.layer.cornerRadius = fullscreen ? 0.0 : 20.0;
    self.layer.shadowOpacity = fullscreen ? 0.0 : 0.28;
    if ([materialView isKindOfClass:UIVisualEffectView.class]) {
        materialView.layer.cornerRadius = fullscreen ? 0.0 : 20.0;
    }
    [self setNeedsLayout];
    [self layoutIfNeeded];
}

@end

NS_ASSUME_NONNULL_END
