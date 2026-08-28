/*
 * Mosaic — iPadOS desktop shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop workspace chrome, wallpaper, edge-reveal dock and library window host.
 * Changelog:
 * - 2026-08-28: make repeated dock-edge changes constraint-safe and preserve shortcut navigation.
 * - 2026-08-28: initial desktop-oriented mobile shell.
 */
#import "MosaicDesktopController.h"

#import "MosaicDesktopAppearance.h"
#import "MosaicDesktopDockView.h"
#import "MosaicGridController+ShortcutRouting.h"
#import "MosaicGridController.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsSidebarController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kThemeKey = @"MOSAICTheme";
static NSString* const kReduceMotionKey = @"MOSAICReduceMotion";

@interface MosaicDesktopController () <MosaicDesktopDockViewDelegate, UIGestureRecognizerDelegate>
@property(nonatomic, strong) MOSAICWallpaperView* wallpaperView;
@property(nonatomic, strong) UIVisualEffectView* menuBar;
@property(nonatomic, strong) UILabel* menuTitleLabel;
@property(nonatomic, strong) UILabel* clockLabel;
@property(nonatomic, strong) NSTimer* clockTimer;

@property(nonatomic, strong) UIView* libraryWindow;
@property(nonatomic, strong) UIVisualEffectView* libraryTitleBar;
@property(nonatomic, strong) UILabel* libraryTitleLabel;
@property(nonatomic, strong) UIButton* minimizeLibraryButton;
@property(nonatomic, strong) UIButton* zoomLibraryButton;
@property(nonatomic, assign) BOOL libraryWindowZoomed;
@property(nonatomic, assign) BOOL libraryWindowVisible;

@property(nonatomic, strong) MosaicGridController* gridController;
@property(nonatomic, strong) UINavigationController* libraryNavigationController;
@property(nonatomic, strong) MosaicDesktopDockView* dockView;

@property(nonatomic, strong) NSLayoutConstraint* libraryLeadingConstraint;
@property(nonatomic, strong) NSLayoutConstraint* libraryTrailingConstraint;
@property(nonatomic, strong) NSLayoutConstraint* libraryTopConstraint;
@property(nonatomic, strong) NSLayoutConstraint* libraryBottomConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockLeadingConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockTrailingConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockTopConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockBottomConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockWidthConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockHeightConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockCenterXConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockCenterYConstraint;

@property(nonatomic, assign) BOOL dockVisible;
@property(nonatomic, assign) NSUInteger dockVisibilityGeneration;
@end

@implementation MosaicDesktopController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.libraryWindowVisible = YES;
    self.libraryWindowZoomed = NO;

    [self buildWallpaper];
    [self buildMenuBar];
    [self buildLibraryWindow];
    [self buildDock];
    [self installDesktopGestures];
    [self applyAppearanceAnimated:NO];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(appearanceDidChange:)
                                               name:MOSAICDesktopAppearanceDidChangeNotification
                                             object:MOSAICDesktopAppearance.sharedAppearance];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(libraryChanged:)
                                               name:UIApplicationWillEnterForegroundNotification
                                             object:nil];

    self.clockTimer = [NSTimer scheduledTimerWithTimeInterval:30.0
                                                       target:self
                                                     selector:@selector(updateClock)
                                                     userInfo:nil
                                                      repeats:YES];
    [self updateClock];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.clockTimer invalidate];
}

#pragma mark - Construction

- (void)buildWallpaper {
    self.wallpaperView = [[MOSAICWallpaperView alloc] initWithFrame:CGRectZero];
    self.wallpaperView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.wallpaperView];
    [NSLayoutConstraint activateConstraints:@[
        [self.wallpaperView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.wallpaperView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.wallpaperView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.wallpaperView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (void)buildMenuBar {
    self.menuBar = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial]];
    self.menuBar.translatesAutoresizingMaskIntoConstraints = NO;
    self.menuBar.layer.cornerRadius = 15.0;
    self.menuBar.layer.cornerCurve = kCACornerCurveContinuous;
    self.menuBar.clipsToBounds = YES;
    [self.view addSubview:self.menuBar];

    self.menuTitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.menuTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.menuTitleLabel.text = @"Mosaic";
    self.menuTitleLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightSemibold];
    self.menuTitleLabel.textColor = UIColor.labelColor;
    [self.menuBar.contentView addSubview:self.menuTitleLabel];

    UILabel* desktopLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    desktopLabel.translatesAutoresizingMaskIntoConstraints = NO;
    desktopLabel.text = @"Desktop";
    desktopLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightRegular];
    desktopLabel.textColor = UIColor.secondaryLabelColor;
    [self.menuBar.contentView addSubview:desktopLabel];

    self.clockLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.clockLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.clockLabel.font = [UIFont monospacedDigitSystemFontOfSize:13.0
                                                            weight:UIFontWeightMedium];
    self.clockLabel.textColor = UIColor.secondaryLabelColor;
    self.clockLabel.textAlignment = NSTextAlignmentRight;
    [self.menuBar.contentView addSubview:self.clockLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.menuBar.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:8.0],
        [self.menuBar.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:18.0],
        [self.menuBar.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-18.0],
        [self.menuBar.heightAnchor constraintEqualToConstant:34.0],
        [self.menuTitleLabel.leadingAnchor constraintEqualToAnchor:self.menuBar.contentView.leadingAnchor constant:14.0],
        [self.menuTitleLabel.centerYAnchor constraintEqualToAnchor:self.menuBar.contentView.centerYAnchor],
        [desktopLabel.leadingAnchor constraintEqualToAnchor:self.menuTitleLabel.trailingAnchor constant:14.0],
        [desktopLabel.centerYAnchor constraintEqualToAnchor:self.menuBar.contentView.centerYAnchor],
        [self.clockLabel.trailingAnchor constraintEqualToAnchor:self.menuBar.contentView.trailingAnchor constant:-14.0],
        [self.clockLabel.centerYAnchor constraintEqualToAnchor:self.menuBar.contentView.centerYAnchor],
    ]];
}

- (UIButton*)titleBarButtonWithSymbol:(NSString*)symbol
                         accessibility:(NSString*)accessibility
                                action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.baseForegroundColor = UIColor.secondaryLabelColor;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    button.configuration = configuration;
    button.accessibilityLabel = accessibility;
    [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:34.0],
        [button.heightAnchor constraintEqualToConstant:30.0],
    ]];
    return button;
}

- (void)buildLibraryWindow {
    self.libraryWindow = [[UIView alloc] initWithFrame:CGRectZero];
    self.libraryWindow.translatesAutoresizingMaskIntoConstraints = NO;
    self.libraryWindow.backgroundColor = UIColor.secondarySystemBackgroundColor;
    self.libraryWindow.layer.cornerRadius = 22.0;
    self.libraryWindow.layer.cornerCurve = kCACornerCurveContinuous;
    self.libraryWindow.layer.masksToBounds = NO;
    self.libraryWindow.layer.shadowColor = UIColor.blackColor.CGColor;
    self.libraryWindow.layer.shadowOpacity = 0.25;
    self.libraryWindow.layer.shadowRadius = 28.0;
    self.libraryWindow.layer.shadowOffset = CGSizeMake(0.0, 12.0);
    [self.view addSubview:self.libraryWindow];

    UIView* clippedContent = [[UIView alloc] initWithFrame:CGRectZero];
    clippedContent.translatesAutoresizingMaskIntoConstraints = NO;
    clippedContent.backgroundColor = UIColor.secondarySystemBackgroundColor;
    clippedContent.layer.cornerRadius = 22.0;
    clippedContent.layer.cornerCurve = kCACornerCurveContinuous;
    clippedContent.clipsToBounds = YES;
    [self.libraryWindow addSubview:clippedContent];

    self.libraryTitleBar = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial]];
    self.libraryTitleBar.translatesAutoresizingMaskIntoConstraints = NO;
    [clippedContent addSubview:self.libraryTitleBar];

    self.libraryTitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.libraryTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.libraryTitleLabel.text = @"Applications";
    self.libraryTitleLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.libraryTitleLabel.textColor = UIColor.secondaryLabelColor;
    [self.libraryTitleBar.contentView addSubview:self.libraryTitleLabel];

    self.minimizeLibraryButton = [self titleBarButtonWithSymbol:@"minus"
                                                  accessibility:@"Riduci libreria ad icona"
                                                         action:@selector(minimizeLibraryWindow)];
    self.zoomLibraryButton = [self titleBarButtonWithSymbol:@"arrow.up.left.and.arrow.down.right"
                                               accessibility:@"Ingrandisci libreria"
                                                      action:@selector(toggleLibraryZoom)];
    [self.libraryTitleBar.contentView addSubview:self.minimizeLibraryButton];
    [self.libraryTitleBar.contentView addSubview:self.zoomLibraryButton];

    self.gridController = [[MosaicGridController alloc] init];
    self.libraryNavigationController = [[UINavigationController alloc]
        initWithRootViewController:self.gridController];
    [self addChildViewController:self.libraryNavigationController];
    UIView* navigationView = self.libraryNavigationController.view;
    navigationView.translatesAutoresizingMaskIntoConstraints = NO;
    [clippedContent addSubview:navigationView];
    [self.libraryNavigationController didMoveToParentViewController:self];

    // Force the grid to construct its normal toolbar before adding the shortcut
    // item. This preserves the existing launch/import/store behavior while the
    // desktop shell remains only a presenter around it.
    [self.gridController loadViewIfNeeded];
    [self.gridController installMosaicShortcutNavigationItem];

    UINavigationBarAppearance* barAppearance = [[UINavigationBarAppearance alloc] init];
    [barAppearance configureWithTransparentBackground];
    barAppearance.backgroundEffect = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
    self.libraryNavigationController.navigationBar.standardAppearance = barAppearance;
    self.libraryNavigationController.navigationBar.scrollEdgeAppearance = barAppearance;
    self.libraryNavigationController.navigationBar.compactAppearance = barAppearance;

    [NSLayoutConstraint activateConstraints:@[
        [clippedContent.topAnchor constraintEqualToAnchor:self.libraryWindow.topAnchor],
        [clippedContent.bottomAnchor constraintEqualToAnchor:self.libraryWindow.bottomAnchor],
        [clippedContent.leadingAnchor constraintEqualToAnchor:self.libraryWindow.leadingAnchor],
        [clippedContent.trailingAnchor constraintEqualToAnchor:self.libraryWindow.trailingAnchor],
        [self.libraryTitleBar.topAnchor constraintEqualToAnchor:clippedContent.topAnchor],
        [self.libraryTitleBar.leadingAnchor constraintEqualToAnchor:clippedContent.leadingAnchor],
        [self.libraryTitleBar.trailingAnchor constraintEqualToAnchor:clippedContent.trailingAnchor],
        [self.libraryTitleBar.heightAnchor constraintEqualToConstant:36.0],
        [self.minimizeLibraryButton.leadingAnchor constraintEqualToAnchor:self.libraryTitleBar.contentView.leadingAnchor constant:8.0],
        [self.minimizeLibraryButton.centerYAnchor constraintEqualToAnchor:self.libraryTitleBar.contentView.centerYAnchor],
        [self.zoomLibraryButton.leadingAnchor constraintEqualToAnchor:self.minimizeLibraryButton.trailingAnchor constant:2.0],
        [self.zoomLibraryButton.centerYAnchor constraintEqualToAnchor:self.libraryTitleBar.contentView.centerYAnchor],
        [self.libraryTitleLabel.centerXAnchor constraintEqualToAnchor:self.libraryTitleBar.contentView.centerXAnchor],
        [self.libraryTitleLabel.centerYAnchor constraintEqualToAnchor:self.libraryTitleBar.contentView.centerYAnchor],
        [navigationView.topAnchor constraintEqualToAnchor:self.libraryTitleBar.bottomAnchor],
        [navigationView.bottomAnchor constraintEqualToAnchor:clippedContent.bottomAnchor],
        [navigationView.leadingAnchor constraintEqualToAnchor:clippedContent.leadingAnchor],
        [navigationView.trailingAnchor constraintEqualToAnchor:clippedContent.trailingAnchor],
    ]];

    self.libraryLeadingConstraint = [self.libraryWindow.leadingAnchor
        constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:26.0];
    self.libraryTrailingConstraint = [self.libraryWindow.trailingAnchor
        constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-26.0];
    self.libraryTopConstraint = [self.libraryWindow.topAnchor
        constraintEqualToAnchor:self.menuBar.bottomAnchor constant:18.0];
    self.libraryBottomConstraint = [self.libraryWindow.bottomAnchor
        constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-24.0];
    [NSLayoutConstraint activateConstraints:@[
        self.libraryLeadingConstraint,
        self.libraryTrailingConstraint,
        self.libraryTopConstraint,
        self.libraryBottomConstraint,
    ]];
}

- (void)buildDock {
    self.dockView = [[MosaicDesktopDockView alloc] initWithFrame:CGRectZero];
    self.dockView.delegate = self;
    [self.view addSubview:self.dockView];
    [self installDockConstraintsForEdge:MOSAICDesktopAppearance.sharedAppearance.dockEdge];

    UIPanGestureRecognizer* dismissPan = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(dockPan:)];
    dismissPan.delegate = self;
    [self.dockView addGestureRecognizer:dismissPan];
}

- (void)installDesktopGestures {
    for (NSNumber* edgeNumber in @[
             @(UIRectEdgeLeft), @(UIRectEdgeRight), @(UIRectEdgeBottom)
         ]) {
        UIScreenEdgePanGestureRecognizer* gesture = [[UIScreenEdgePanGestureRecognizer alloc]
            initWithTarget:self action:@selector(screenEdgePan:)];
        gesture.edges = (UIRectEdge)edgeNumber.unsignedIntegerValue;
        gesture.delegate = self;
        [self.view addGestureRecognizer:gesture];
    }

    UITapGestureRecognizer* backgroundTap = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(backgroundTapped:)];
    backgroundTap.delegate = self;
    backgroundTap.cancelsTouchesInView = NO;
    [self.wallpaperView addGestureRecognizer:backgroundTap];
    self.wallpaperView.userInteractionEnabled = YES;
}

#pragma mark - Appearance

- (void)appearanceDidChange:(NSNotification*)notification {
    (void)notification;
    [self applyAppearanceAnimated:YES];
}

- (void)applyTheme {
    NSString* theme = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey] ?: @"Automatico";
    if ([theme isEqualToString:@"Chiaro"]) {
        self.overrideUserInterfaceStyle = UIUserInterfaceStyleLight;
    } else if ([theme isEqualToString:@"Scuro"]) {
        self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    } else {
        self.overrideUserInterfaceStyle = UIUserInterfaceStyleUnspecified;
    }
}

- (void)applyAppearanceAnimated:(BOOL)animated {
    [self applyTheme];
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    self.dockView.edge = appearance.dockEdge;
    [self installDockConstraintsForEdge:appearance.dockEdge];

    if (!appearance.dockAutoHide) {
        self.dockVisible = YES;
    }
    void (^changes)(void) = ^{
        [self updateDockTransform];
        [self updateLibraryInsetsForDock];
        [self.view layoutIfNeeded];
    };
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
    if (animated && !reduceMotion) {
        [UIView animateWithDuration:0.28
                              delay:0.0
             usingSpringWithDamping:0.88
              initialSpringVelocity:0.0
                            options:UIViewAnimationOptionBeginFromCurrentState
                         animations:changes
                         completion:nil];
    } else {
        changes();
    }
}

- (void)deactivateDockConstraints {
    NSMutableArray<NSLayoutConstraint*>* constraints = [NSMutableArray array];
    NSArray* candidates = @[
        self.dockLeadingConstraint ?: NSNull.null,
        self.dockTrailingConstraint ?: NSNull.null,
        self.dockTopConstraint ?: NSNull.null,
        self.dockBottomConstraint ?: NSNull.null,
        self.dockWidthConstraint ?: NSNull.null,
        self.dockHeightConstraint ?: NSNull.null,
        self.dockCenterXConstraint ?: NSNull.null,
        self.dockCenterYConstraint ?: NSNull.null,
    ];
    for (id candidate in candidates) {
        if ([candidate isKindOfClass:NSLayoutConstraint.class]) {
            [constraints addObject:(NSLayoutConstraint*)candidate];
        }
    }
    [NSLayoutConstraint deactivateConstraints:constraints];
    self.dockLeadingConstraint = nil;
    self.dockTrailingConstraint = nil;
    self.dockTopConstraint = nil;
    self.dockBottomConstraint = nil;
    self.dockWidthConstraint = nil;
    self.dockHeightConstraint = nil;
    self.dockCenterXConstraint = nil;
    self.dockCenterYConstraint = nil;
}

- (void)installDockConstraintsForEdge:(MOSAICDockEdge)edge {
    [self deactivateDockConstraints];

    if (edge == MOSAICDockEdgeBottom) {
        self.dockLeadingConstraint = [self.dockView.leadingAnchor
            constraintGreaterThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:18.0];
        self.dockTrailingConstraint = [self.dockView.trailingAnchor
            constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-18.0];
        self.dockBottomConstraint = [self.dockView.bottomAnchor
            constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-12.0];
        self.dockHeightConstraint = [self.dockView.heightAnchor constraintEqualToConstant:80.0];
        self.dockCenterXConstraint = [self.dockView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor];
        [NSLayoutConstraint activateConstraints:@[
            self.dockLeadingConstraint,
            self.dockTrailingConstraint,
            self.dockBottomConstraint,
            self.dockHeightConstraint,
            self.dockCenterXConstraint,
        ]];
        return;
    }

    self.dockTopConstraint = [self.dockView.topAnchor
        constraintGreaterThanOrEqualToAnchor:self.menuBar.bottomAnchor constant:16.0];
    self.dockBottomConstraint = [self.dockView.bottomAnchor
        constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-18.0];
    self.dockWidthConstraint = [self.dockView.widthAnchor constraintEqualToConstant:80.0];
    self.dockCenterYConstraint = [self.dockView.centerYAnchor
        constraintEqualToAnchor:self.view.centerYAnchor constant:18.0];
    if (edge == MOSAICDockEdgeLeft) {
        self.dockLeadingConstraint = [self.dockView.leadingAnchor
            constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:12.0];
        [NSLayoutConstraint activateConstraints:@[
            self.dockLeadingConstraint, self.dockTopConstraint,
            self.dockBottomConstraint, self.dockWidthConstraint, self.dockCenterYConstraint,
        ]];
    } else {
        self.dockTrailingConstraint = [self.dockView.trailingAnchor
            constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-12.0];
        [NSLayoutConstraint activateConstraints:@[
            self.dockTrailingConstraint, self.dockTopConstraint,
            self.dockBottomConstraint, self.dockWidthConstraint, self.dockCenterYConstraint,
        ]];
    }
}

- (CGAffineTransform)hiddenDockTransform {
    MOSAICDockEdge edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    if (edge == MOSAICDockEdgeRight) return CGAffineTransformMakeTranslation(120.0, 0.0);
    if (edge == MOSAICDockEdgeBottom) return CGAffineTransformMakeTranslation(0.0, 120.0);
    return CGAffineTransformMakeTranslation(-120.0, 0.0);
}

- (void)updateDockTransform {
    self.dockView.transform = self.dockVisible ? CGAffineTransformIdentity : [self hiddenDockTransform];
    self.dockView.alpha = self.dockVisible ? 1.0 : 0.0;
    self.dockView.userInteractionEnabled = self.dockVisible;
}

- (void)updateLibraryInsetsForDock {
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    CGFloat left = 26.0;
    CGFloat right = -26.0;
    CGFloat bottom = -24.0;
    if (appearance.dockLayoutMode == MOSAICDockLayoutModePinned && self.dockVisible) {
        if (appearance.dockEdge == MOSAICDockEdgeLeft) left = 112.0;
        if (appearance.dockEdge == MOSAICDockEdgeRight) right = -112.0;
        if (appearance.dockEdge == MOSAICDockEdgeBottom) bottom = -112.0;
    }
    if (self.libraryWindowZoomed) {
        left = appearance.dockLayoutMode == MOSAICDockLayoutModePinned && self.dockVisible &&
            appearance.dockEdge == MOSAICDockEdgeLeft ? 100.0 : 10.0;
        right = appearance.dockLayoutMode == MOSAICDockLayoutModePinned && self.dockVisible &&
            appearance.dockEdge == MOSAICDockEdgeRight ? -100.0 : -10.0;
        bottom = appearance.dockLayoutMode == MOSAICDockLayoutModePinned && self.dockVisible &&
            appearance.dockEdge == MOSAICDockEdgeBottom ? -100.0 : -10.0;
    }
    self.libraryLeadingConstraint.constant = left;
    self.libraryTrailingConstraint.constant = right;
    self.libraryBottomConstraint.constant = bottom;
    self.libraryTopConstraint.constant = self.libraryWindowZoomed ? 8.0 : 18.0;
}

#pragma mark - Dock visibility and gestures

- (BOOL)edgeGestureMatchesPreference:(UIScreenEdgePanGestureRecognizer*)gesture {
    MOSAICDockEdge edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    return (edge == MOSAICDockEdgeLeft && gesture.edges == UIRectEdgeLeft) ||
           (edge == MOSAICDockEdgeRight && gesture.edges == UIRectEdgeRight) ||
           (edge == MOSAICDockEdgeBottom && gesture.edges == UIRectEdgeBottom);
}

- (void)screenEdgePan:(UIScreenEdgePanGestureRecognizer*)gesture {
    if (![self edgeGestureMatchesPreference:gesture]) return;
    if (gesture.state == UIGestureRecognizerStateBegan ||
        gesture.state == UIGestureRecognizerStateChanged) {
        [self revealDock];
    }
}

- (void)dockPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateEnded) return;
    CGPoint velocity = [gesture velocityInView:self.dockView];
    MOSAICDockEdge edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    BOOL outward = (edge == MOSAICDockEdgeLeft && velocity.x < -500.0) ||
                   (edge == MOSAICDockEdgeRight && velocity.x > 500.0) ||
                   (edge == MOSAICDockEdgeBottom && velocity.y > 500.0);
    if (outward && MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) {
        [self hideDock];
    }
}

- (void)backgroundTapped:(UITapGestureRecognizer*)gesture {
    (void)gesture;
    if (MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) {
        [self hideDock];
    }
}

- (void)revealDock {
    self.dockVisible = YES;
    self.dockVisibilityGeneration += 1;
    NSUInteger generation = self.dockVisibilityGeneration;
    [self applyAppearanceAnimated:YES];
    if (!MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        if (generation == self.dockVisibilityGeneration &&
            MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) {
            [self hideDock];
        }
    });
}

- (void)hideDock {
    if (!MOSAICDesktopAppearance.sharedAppearance.dockAutoHide || !self.dockVisible) return;
    self.dockVisibilityGeneration += 1;
    self.dockVisible = NO;
    [self applyAppearanceAnimated:YES];
}

#pragma mark - Library window

- (void)minimizeLibraryWindow {
    if (!self.libraryWindowVisible) return;
    self.libraryWindowVisible = NO;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
    void (^changes)(void) = ^{
        self.libraryWindow.alpha = 0.0;
        self.libraryWindow.transform = CGAffineTransformMakeScale(0.92, 0.92);
    };
    void (^completion)(BOOL) = ^(BOOL finished) {
        (void)finished;
        self.libraryWindow.hidden = YES;
    };
    if (reduceMotion) {
        changes();
        completion(YES);
    } else {
        [UIView animateWithDuration:0.20 animations:changes completion:completion];
    }
    [self revealDock];
}

- (void)restoreLibraryWindow {
    if (self.libraryWindowVisible) {
        [self.view bringSubviewToFront:self.libraryWindow];
        [self.view bringSubviewToFront:self.dockView];
        return;
    }
    self.libraryWindowVisible = YES;
    self.libraryWindow.hidden = NO;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
    void (^changes)(void) = ^{
        self.libraryWindow.alpha = 1.0;
        self.libraryWindow.transform = CGAffineTransformIdentity;
    };
    if (reduceMotion) {
        changes();
    } else {
        [UIView animateWithDuration:0.22 animations:changes];
    }
    [self.view bringSubviewToFront:self.libraryWindow];
    [self.view bringSubviewToFront:self.dockView];
}

- (void)toggleLibraryZoom {
    self.libraryWindowZoomed = !self.libraryWindowZoomed;
    NSString* symbol = self.libraryWindowZoomed
        ? @"arrow.down.right.and.arrow.up.left"
        : @"arrow.up.left.and.arrow.down.right";
    UIButtonConfiguration* configuration = self.zoomLibraryButton.configuration;
    configuration.image = [UIImage systemImageNamed:symbol];
    self.zoomLibraryButton.configuration = configuration;
    [self applyAppearanceAnimated:YES];
}

#pragma mark - Dock delegate

- (void)desktopDock:(MosaicDesktopDockView*)dock didActivateEntry:(MOSAICLibraryEntry*)entry {
    (void)dock;
    NSString* escaped = [entry.entryID stringByAddingPercentEncodingWithAllowedCharacters:
        NSCharacterSet.URLPathAllowedCharacterSet];
    NSURL* url = [NSURL URLWithString:[NSString stringWithFormat:@"mosaic://launch/%@", escaped ?: @""]];
    if (url != nil) {
        [self.gridController handleMosaicLaunchURL:url];
    }
    [self revealDock];
}

- (void)desktopDockDidRequestLibrary:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self restoreLibraryWindow];
    [self revealDock];
}

- (void)desktopDockDidRequestSettings:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self presentSettings];
}

- (void)desktopDockDidRequestEdgeChange:(MosaicDesktopDockView*)dock {
    (void)dock;
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    if (appearance.dockEdge == MOSAICDockEdgeLeft) {
        appearance.dockEdge = MOSAICDockEdgeRight;
    } else if (appearance.dockEdge == MOSAICDockEdgeRight) {
        appearance.dockEdge = MOSAICDockEdgeBottom;
    } else {
        appearance.dockEdge = MOSAICDockEdgeLeft;
    }
    [self revealDock];
}

#pragma mark - Settings / clock

- (void)presentSettings {
    MosaicSettingsSidebarController* sidebar = [[MosaicSettingsSidebarController alloc] init];
    UINavigationController* sidebarNav = [[UINavigationController alloc]
        initWithRootViewController:sidebar];
    MosaicSettingsController* detail = [[MosaicSettingsController alloc]
        initWithCategory:MOSAICSettingsCategoryInteraction];
    UINavigationController* detailNav = [[UINavigationController alloc]
        initWithRootViewController:detail];

    UISplitViewController* split = [[UISplitViewController alloc] init];
    split.primaryBackgroundStyle = UISplitViewControllerBackgroundStyleSidebar;
    split.preferredDisplayMode = UISplitViewControllerDisplayModeOneBesideSecondary;
    split.viewControllers = @[ sidebarNav, detailNav ];
    split.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:split animated:YES completion:nil];
}

- (void)updateClock {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateFormat = @"EEE d MMM  HH:mm";
    self.clockLabel.text = [formatter stringFromDate:NSDate.date];
}

- (void)libraryChanged:(NSNotification*)notification {
    (void)notification;
    [self.dockView reloadApplications];
}

#pragma mark - Public routing

- (void)importExternalURLs:(NSArray<NSURL*>*)urls {
    [self restoreLibraryWindow];
    [self.gridController importExternalURLs:urls];
    [self.dockView reloadApplications];
}

- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath {
    [self.gridController runAutomationForBundleIdentifier:bundleIdentifier importPath:importPath];
}

- (BOOL)handleMosaicLaunchURL:(NSURL*)url {
    return [self.gridController handleMosaicLaunchURL:url];
}

#pragma mark - Gesture recognizer delegate

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
       shouldReceiveTouch:(UITouch*)touch {
    if ([gestureRecognizer isKindOfClass:UITapGestureRecognizer.class]) {
        return [touch.view isDescendantOfView:self.wallpaperView];
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END
