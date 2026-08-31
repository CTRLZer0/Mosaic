/*
 * Mosaic — macOS-style desktop window presentation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native-looking traffic lights and chrome suppression for dedicated
 *         fullscreen Spaces without changing window/process ownership.
 * Changelog:
 * - 2026-08-29: add macOS traffic-light visuals and fullscreen chrome mode.
 * - 2026-08-29: add an enlarged touch reveal for fullscreen window chrome.
 */
#import "MosaicDesktopWindowView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicTrafficGlyphKey = &kMosaicTrafficGlyphKey;
static const void* kMosaicFullscreenHeightConstraintKey = &kMosaicFullscreenHeightConstraintKey;
static const void* kMosaicFullscreenHoverKey = &kMosaicFullscreenHoverKey;
static const void* kMosaicFullscreenTapKey = &kMosaicFullscreenTapKey;
static const void* kMosaicFullscreenPresentationKey = &kMosaicFullscreenPresentationKey;
static const void* kMosaicFullscreenChromeVisibleKey = &kMosaicFullscreenChromeVisibleKey;
static const void* kMosaicFullscreenChromeTouchExpandedKey =
    &kMosaicFullscreenChromeTouchExpandedKey;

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
- (void)mosaic_fullscreenHover:(UIHoverGestureRecognizer*)gesture;
- (void)mosaic_fullscreenTap:(UITapGestureRecognizer*)gesture;
- (void)mosaic_setFullscreenChromeVisible:(BOOL)visible;
- (void)mosaic_setFullscreenChromeVisible:(BOOL)visible touchExpanded:(BOOL)touchExpanded;
- (void)mosaic_revealFullscreenChromeForTouch;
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
    if (@available(iOS 13.4, *)) {
        // The title bar is collapsed while a window owns a dedicated
        // fullscreen Space. Keep a hover recognizer on the window itself so
        // moving the pointer to the top edge can reveal the controls again.
        UIHoverGestureRecognizer* fullscreenHover = [[UIHoverGestureRecognizer alloc]
            initWithTarget:window action:@selector(mosaic_fullscreenHover:)];
        [window addGestureRecognizer:fullscreenHover];
        objc_setAssociatedObject(window, kMosaicFullscreenHoverKey,
                                 fullscreenHover, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }

    // A finger has no hover phase. A tap in the top reveal zone makes the
    // collapsed controls discoverable on touch-only iPad sessions as well.
    UITapGestureRecognizer* fullscreenTap = [[UITapGestureRecognizer alloc]
        initWithTarget:window action:@selector(mosaic_fullscreenTap:)];
    fullscreenTap.cancelsTouchesInView = NO;
    fullscreenTap.delaysTouchesBegan = NO;
    [window addGestureRecognizer:fullscreenTap];
    objc_setAssociatedObject(window, kMosaicFullscreenTapKey,
                             fullscreenTap, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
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

- (void)mosaic_fullscreenHover:(UIHoverGestureRecognizer*)gesture API_AVAILABLE(ios(13.4)) {
    MosaicDesktopWindowView* window = [gesture.view isKindOfClass:MosaicDesktopWindowView.class]
        ? (MosaicDesktopWindowView*)gesture.view : nil;
    if (window == nil ||
        ![objc_getAssociatedObject(window, kMosaicFullscreenPresentationKey) boolValue]) {
        return;
    }

    BOOL pointerInsideTopEdge = NO;
    if (gesture.state == UIGestureRecognizerStateBegan ||
        gesture.state == UIGestureRecognizerStateChanged) {
        CGPoint location = [gesture locationInView:window];
        pointerInsideTopEdge = location.y <= 64.0;
    }

    BOOL visible = [objc_getAssociatedObject(window, kMosaicFullscreenChromeVisibleKey) boolValue];
    BOOL touchExpanded = [objc_getAssociatedObject(window,
                                                   kMosaicFullscreenChromeTouchExpandedKey) boolValue];
    if (visible != pointerInsideTopEdge || touchExpanded) {
        // A pointer reveal always uses the compact mouse-sized toolbar. This
        // also collapses a previously enlarged touch toolbar as soon as a
        // mouse/trackpad enters the title-bar zone.
        [window mosaic_setFullscreenChromeVisible:pointerInsideTopEdge touchExpanded:NO];
    }
}

- (void)mosaic_fullscreenTap:(UITapGestureRecognizer*)gesture {
    MosaicDesktopWindowView* window = [gesture.view isKindOfClass:MosaicDesktopWindowView.class]
        ? (MosaicDesktopWindowView*)gesture.view : nil;
    if (window == nil ||
        ![objc_getAssociatedObject(window, kMosaicFullscreenPresentationKey) boolValue] ||
        gesture.state != UIGestureRecognizerStateEnded) {
        return;
    }

    CGPoint location = [gesture locationInView:window];
    if (location.y <= 80.0) {
        [window mosaic_setFullscreenChromeVisible:YES touchExpanded:YES];
    }
}

- (void)mosaic_setFullscreenChromeVisible:(BOOL)visible {
    [self mosaic_setFullscreenChromeVisible:visible touchExpanded:NO];
}

- (void)mosaic_setFullscreenChromeVisible:(BOOL)visible
                            touchExpanded:(BOOL)touchExpanded {
    UIVisualEffectView* titleBar = MOSAICSafeValueForKey(self, @"titleBar");
    if (![titleBar isKindOfClass:UIVisualEffectView.class]) return;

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

    BOOL expanded = visible && touchExpanded;
    NSNumber* previousVisible = objc_getAssociatedObject(
        self, kMosaicFullscreenChromeVisibleKey);
    NSNumber* previousExpanded = objc_getAssociatedObject(
        self, kMosaicFullscreenChromeTouchExpandedKey);
    if (previousVisible != nil && previousExpanded != nil &&
        previousVisible.boolValue == visible &&
        previousExpanded.boolValue == expanded) {
        return;
    }
    objc_setAssociatedObject(self, kMosaicFullscreenChromeVisibleKey, @(visible),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, kMosaicFullscreenChromeTouchExpandedKey, @(expanded),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (heightConstraint != nil) heightConstraint.constant = visible ? (expanded ? 64.0 : 40.0) : 0.0;

    UIButton* closeButton = MOSAICSafeValueForKey(self, @"closeButton");
    UIButton* minimizeButton = MOSAICSafeValueForKey(self, @"minimizeButton");
    UIButton* zoomButton = MOSAICSafeValueForKey(self, @"zoomButton");
    NSArray<UIButton*>* chromeButtons = @[
        [closeButton isKindOfClass:UIButton.class] ? closeButton : (id)[NSNull null],
        [minimizeButton isKindOfClass:UIButton.class] ? minimizeButton : (id)[NSNull null],
        [zoomButton isKindOfClass:UIButton.class] ? zoomButton : (id)[NSNull null],
    ];
    for (id candidate in chromeButtons) {
        if (![candidate isKindOfClass:UIButton.class]) continue;
        UIButton* button = (UIButton*)candidate;
        NSLayoutConstraint* width = nil;
        NSLayoutConstraint* height = nil;
        for (NSLayoutConstraint* constraint in button.constraints) {
            if (constraint.firstItem != button || constraint.secondItem != nil) continue;
            if (constraint.firstAttribute == NSLayoutAttributeWidth) width = constraint;
            if (constraint.firstAttribute == NSLayoutAttributeHeight) height = constraint;
        }
        if (width != nil) width.constant = expanded ? 42.0 : 26.0;
        if (height != nil) height.constant = expanded ? 42.0 : 26.0;
    }

    UIImageView* titleIconView = MOSAICSafeValueForKey(self, @"titleIconView");
    if ([titleIconView isKindOfClass:UIImageView.class]) {
        for (NSLayoutConstraint* constraint in titleIconView.constraints) {
            if (constraint.firstItem != titleIconView || constraint.secondItem != nil) continue;
            if (constraint.firstAttribute == NSLayoutAttributeWidth ||
                constraint.firstAttribute == NSLayoutAttributeHeight) {
                constraint.constant = expanded ? 28.0 : 20.0;
            }
        }
    }
    UILabel* titleLabel = MOSAICSafeValueForKey(self, @"titleLabel");
    if ([titleLabel isKindOfClass:UILabel.class]) {
        titleLabel.font = [UIFont systemFontOfSize:expanded ? 16.0 : 13.0
                                               weight:UIFontWeightSemibold];
    }
    titleBar.hidden = NO;
    titleBar.alpha = visible ? 1.0 : 0.0;
    [self setNeedsLayout];
    [UIView animateWithDuration:0.14
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionAllowUserInteraction |
                                UIViewAnimationOptionCurveEaseOut
                     animations:^{ [self layoutIfNeeded]; }
                     completion:nil];
}

- (void)mosaic_revealFullscreenChromeForTouch {
    if (![objc_getAssociatedObject(self, kMosaicFullscreenPresentationKey) boolValue]) return;
    [self mosaic_setFullscreenChromeVisible:YES touchExpanded:YES];
}

- (void)mosaic_setFullscreenPresentation:(BOOL)fullscreen {
    NSNumber* previousPresentation = objc_getAssociatedObject(
        self, kMosaicFullscreenPresentationKey);
    if (previousPresentation != nil &&
        previousPresentation.boolValue == fullscreen) {
        return;
    }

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
        BOOL visible = fullscreen
            ? [objc_getAssociatedObject(self, kMosaicFullscreenChromeVisibleKey) boolValue]
            : YES;
        if (fullscreen && ![objc_getAssociatedObject(self, kMosaicFullscreenPresentationKey) boolValue]) {
            visible = NO;
        }
        objc_setAssociatedObject(self, kMosaicFullscreenPresentationKey, @(fullscreen),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [self mosaic_setFullscreenChromeVisible:fullscreen ? visible : YES
                                  touchExpanded:NO];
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
