/*
 * Mosaic — reusable desktop window chrome.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: movable/resizable desktop window shared by Library and guest applications.
 * Changelog:
 * - 2026-09-01: route the green control through dedicated fullscreen semantics.
 * - 2026-08-28: expose move completion and Space membership to workspace policy.
 * - 2026-08-28: leave initial geometry to the desktop workspace.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopWindowView.h"

#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicVisualRole.h"
#import <objc/message.h>

NS_ASSUME_NONNULL_BEGIN

static UIVisualEffect* MOSAICWindowMaterialEffect(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
}

@interface MosaicDesktopWindowView ()
@property(nonatomic, strong) UIVisualEffectView* materialView;
@property(nonatomic, strong) UIVisualEffectView* titleBar;
@property(nonatomic, strong) UIImageView* titleIconView;
@property(nonatomic, readwrite, strong) UILabel* titleLabel;
@property(nonatomic, readwrite, strong) UIView* contentView;
@property(nonatomic, strong) UIButton* minimizeButton;
@property(nonatomic, strong) UIButton* zoomButton;
@property(nonatomic, strong) UIButton* closeButton;
@property(nonatomic, strong) UIImageView* resizeHandle;
@property(nonatomic, assign) CGRect gestureInitialFrame;
@end

@implementation MosaicDesktopWindowView

- (instancetype)initWithTitle:(NSString*)title icon:(UIImage* _Nullable)icon {
    self = [super initWithFrame:CGRectZero];
    if (!self) return nil;

    _windowIdentifier = NSUUID.UUID.UUIDString;
    _spaceIdentifier = @"space.0";
    _minimumWindowSize = CGSizeMake(360.0, 260.0);
    self.backgroundColor = UIColor.clearColor;
    self.mosaicVisualRole = MosaicVisualRoleWindow;
    MOSAICAppleApplyContinuousCorner(self.layer, MOSAICAppleRadiusWindow());
    MOSAICAppleApplyShadow(self.layer, MOSAICAppleShadowElevationWindow);

    self.materialView = [[UIVisualEffectView alloc] initWithEffect:MOSAICWindowMaterialEffect()];
    self.materialView.frame = self.bounds;
    self.materialView.mosaicVisualRole = MosaicVisualRoleWindowSurface;
    self.materialView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    MOSAICAppleApplyContinuousCorner(self.materialView.layer, MOSAICAppleRadiusWindow());
    self.materialView.clipsToBounds = YES;
    [self addSubview:self.materialView];

    self.titleBar = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial]];
    self.titleBar.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleBar.mosaicVisualRole = MosaicVisualRoleWindowTitleBar;
    [self.materialView.contentView addSubview:self.titleBar];

    self.contentView = [[UIView alloc] initWithFrame:CGRectZero];
    self.contentView.translatesAutoresizingMaskIntoConstraints = NO;
    self.contentView.mosaicVisualRole = MosaicVisualRoleWindowContent;
    self.contentView.backgroundColor = UIColor.clearColor;
    self.contentView.clipsToBounds = YES;
    [self.materialView.contentView addSubview:self.contentView];

    self.titleIconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.titleIconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleIconView.mosaicVisualRole = MosaicVisualRoleAppIcon;
    self.titleIconView.contentMode = UIViewContentModeScaleAspectFill;
    self.titleIconView.clipsToBounds = YES;
    self.titleIconView.layer.cornerRadius = 6.0;
    [self.titleBar.contentView addSubview:self.titleIconView];

    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = MOSAICAppleFontChromeTitle();
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.titleLabel.mosaicVisualRole = MosaicVisualRoleSpecValue;
    [self.titleBar.contentView addSubview:self.titleLabel];

    self.closeButton = [self chromeButtonWithSymbol:@"xmark" action:@selector(closeTapped)
                                      accessibility:MOSAICL(@"desktop.window.close")];
    self.minimizeButton = [self chromeButtonWithSymbol:@"minus" action:@selector(minimizeTapped)
                                         accessibility:MOSAICL(@"desktop.window.minimize")];
    self.zoomButton = [self chromeButtonWithSymbol:@"arrow.up.left.and.arrow.down.right"
                                            action:@selector(zoomTapped)
                                     accessibility:MOSAICL(@"desktop.window.zoom")];
    for (UIButton* button in @[ self.closeButton, self.minimizeButton, self.zoomButton ]) {
        [self.titleBar.contentView addSubview:button];
    }

    self.resizeHandle = [[UIImageView alloc]
        initWithImage:[UIImage systemImageNamed:@"arrow.down.right.and.arrow.up.left"]];
    self.resizeHandle.translatesAutoresizingMaskIntoConstraints = NO;
    self.resizeHandle.mosaicVisualRole = MosaicVisualRoleWindowChromeControl;
    self.resizeHandle.tintColor = UIColor.tertiaryLabelColor;
    self.resizeHandle.contentMode = UIViewContentModeCenter;
    self.resizeHandle.userInteractionEnabled = YES;
    self.resizeHandle.accessibilityLabel = MOSAICL(@"ui.desktop_window_view.resize_window");
    [self.materialView.contentView addSubview:self.resizeHandle];

    [NSLayoutConstraint activateConstraints:@[
        [self.titleBar.topAnchor constraintEqualToAnchor:self.materialView.contentView.topAnchor],
        [self.titleBar.leadingAnchor constraintEqualToAnchor:self.materialView.contentView.leadingAnchor],
        [self.titleBar.trailingAnchor constraintEqualToAnchor:self.materialView.contentView.trailingAnchor],
        [self.titleBar.heightAnchor constraintEqualToConstant:40.0],
        [self.closeButton.leadingAnchor constraintEqualToAnchor:self.titleBar.contentView.leadingAnchor constant:8.0],
        [self.closeButton.centerYAnchor constraintEqualToAnchor:self.titleBar.contentView.centerYAnchor],
        [self.minimizeButton.leadingAnchor constraintEqualToAnchor:self.closeButton.trailingAnchor constant:3.0],
        [self.minimizeButton.centerYAnchor constraintEqualToAnchor:self.titleBar.contentView.centerYAnchor],
        [self.zoomButton.leadingAnchor constraintEqualToAnchor:self.minimizeButton.trailingAnchor constant:3.0],
        [self.zoomButton.centerYAnchor constraintEqualToAnchor:self.titleBar.contentView.centerYAnchor],
        [self.titleIconView.leadingAnchor constraintEqualToAnchor:self.zoomButton.trailingAnchor constant:12.0],
        [self.titleIconView.centerYAnchor constraintEqualToAnchor:self.titleBar.contentView.centerYAnchor],
        [self.titleIconView.widthAnchor constraintEqualToConstant:20.0],
        [self.titleIconView.heightAnchor constraintEqualToConstant:20.0],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.titleIconView.trailingAnchor constant:7.0],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.titleBar.contentView.trailingAnchor constant:-14.0],
        [self.titleLabel.centerYAnchor constraintEqualToAnchor:self.titleBar.contentView.centerYAnchor],
        [self.contentView.topAnchor constraintEqualToAnchor:self.titleBar.bottomAnchor],
        [self.contentView.leadingAnchor constraintEqualToAnchor:self.materialView.contentView.leadingAnchor],
        [self.contentView.trailingAnchor constraintEqualToAnchor:self.materialView.contentView.trailingAnchor],
        [self.contentView.bottomAnchor constraintEqualToAnchor:self.materialView.contentView.bottomAnchor],
        [self.resizeHandle.trailingAnchor constraintEqualToAnchor:self.materialView.contentView.trailingAnchor constant:-2.0],
        [self.resizeHandle.bottomAnchor constraintEqualToAnchor:self.materialView.contentView.bottomAnchor constant:-2.0],
        [self.resizeHandle.widthAnchor constraintEqualToConstant:30.0],
        [self.resizeHandle.heightAnchor constraintEqualToConstant:30.0],
    ]];

    UIPanGestureRecognizer* move = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(moveWindow:)];
    [self.titleBar addGestureRecognizer:move];

    UITapGestureRecognizer* focus = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(focusTapped:)];
    focus.cancelsTouchesInView = NO;
    [self addGestureRecognizer:focus];

    UIPanGestureRecognizer* resize = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(resizeWindow:)];
    [self.resizeHandle addGestureRecognizer:resize];

    [self setWindowTitle:title icon:icon];
    return self;
}

- (UIButton*)chromeButtonWithSymbol:(NSString*)symbol
                              action:(SEL)action
                       accessibility:(NSString*)accessibility {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    button.mosaicVisualRole = MosaicVisualRoleWindowChromeControl;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.baseForegroundColor = UIColor.secondaryLabelColor;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(2, 2, 2, 2);
    button.configuration = configuration;
    button.layer.cornerRadius = 13.0;
    button.accessibilityLabel = accessibility;
    [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:26.0],
        [button.heightAnchor constraintEqualToConstant:26.0],
    ]];
    return button;
}

- (void)setWindowTitle:(NSString*)title icon:(UIImage* _Nullable)icon {
    self.titleLabel.text = title.length > 0 ? title : @"Mosaic";
    self.titleIconView.image = icon;
    self.titleIconView.hidden = icon == nil;
}

- (void)focusTapped:(UITapGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded) {
        [self.delegate desktopWindowDidRequestFocus:self];
    }
}

- (void)moveWindow:(UIPanGestureRecognizer*)gesture {
    if (self.zoomed) return;
    if (gesture.state == UIGestureRecognizerStateBegan) {
        self.gestureInitialFrame = self.frame;
        [self.delegate desktopWindowDidRequestFocus:self];
    }
    CGPoint translation = [gesture translationInView:self.superview];
    CGRect frame = self.gestureInitialFrame;
    frame.origin.x += translation.x;
    frame.origin.y += translation.y;
    self.frame = frame;
    if (gesture.state == UIGestureRecognizerStateEnded ||
        gesture.state == UIGestureRecognizerStateCancelled ||
        gesture.state == UIGestureRecognizerStateFailed) {
        [self clampToDesktopBounds:self.superview.bounds];
        id<MosaicDesktopWindowViewDelegate> delegate = self.delegate;
        if ([delegate respondsToSelector:@selector(desktopWindow:didFinishMovingWithFrame:)]) {
            [delegate desktopWindow:self didFinishMovingWithFrame:self.frame];
        }
    }
}

- (void)resizeWindow:(UIPanGestureRecognizer*)gesture {
    if (self.zoomed) return;
    if (gesture.state == UIGestureRecognizerStateBegan) {
        self.gestureInitialFrame = self.frame;
        [self.delegate desktopWindowDidRequestFocus:self];
    }
    CGPoint translation = [gesture translationInView:self.superview];
    CGRect frame = self.gestureInitialFrame;
    frame.size.width = MAX(self.minimumWindowSize.width, frame.size.width + translation.x);
    frame.size.height = MAX(self.minimumWindowSize.height, frame.size.height + translation.y);
    if (self.superview != nil) {
        frame.size.width = MIN(frame.size.width, CGRectGetMaxX(self.superview.bounds) - frame.origin.x - 8.0);
        frame.size.height = MIN(frame.size.height, CGRectGetMaxY(self.superview.bounds) - frame.origin.y - 8.0);
    }
    self.frame = frame;
}

- (void)clampToDesktopBounds:(CGRect)desktopBounds {
    if (CGRectIsEmpty(desktopBounds)) return;
    CGRect frame = self.frame;
    const CGFloat visibleTitle = 72.0;
    frame.size.width = MIN(MAX(frame.size.width, self.minimumWindowSize.width), desktopBounds.size.width);
    frame.size.height = MIN(MAX(frame.size.height, self.minimumWindowSize.height), desktopBounds.size.height);
    frame.origin.x = MIN(MAX(frame.origin.x, CGRectGetMinX(desktopBounds) - frame.size.width + visibleTitle),
                         CGRectGetMaxX(desktopBounds) - visibleTitle);
    frame.origin.y = MIN(MAX(frame.origin.y, CGRectGetMinY(desktopBounds)),
                         CGRectGetMaxY(desktopBounds) - 40.0);
    self.frame = frame;
}

- (void)minimizeTapped {
    [self.delegate desktopWindowDidRequestMinimize:self];
}

- (void)zoomTapped {
    id<MosaicDesktopWindowViewDelegate> delegate = self.delegate;
    if ([delegate respondsToSelector:@selector(desktopWindowDidRequestToggleFullscreen:)]) {
        [delegate desktopWindowDidRequestToggleFullscreen:self];
        return;
    }
    // Keep a compatibility fallback for lightweight presenters that only
    // implement desktop zoom. The main Scene presenter implements fullscreen.
    [delegate desktopWindowDidRequestToggleZoom:self];
}

- (void)closeTapped {
    [self.delegate desktopWindowDidRequestClose:self];
}

@end

NS_ASSUME_NONNULL_END