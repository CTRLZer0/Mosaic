/*
 * Mosaic — iPadOS desktop shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: wallpaper, desktop icons, top chrome, application dock and reusable windows.
 * Changelog:
 * - 2026-08-28: route Library launches through the desktop window presenter.
 * - 2026-08-28: guard concurrent guest execution until isolated slot transport is active.
 * - 2026-08-28: make the empty desktop the startup surface and window guest applications.
 * - 2026-08-28: add persistent desktop icons and pinned+running dock semantics.
 * - 2026-08-28: integrate round Liquid Glass account control into responsive top chrome.
 */
#import "MosaicDesktopController.h"

#import <objc/message.h>

#import "MosaicAccountController.h"
#import "MosaicDefaultWallpaperView.h"
#import "MosaicDesktopAppearance.h"
#import "MosaicDesktopCustomizeController.h"
#import "MosaicDesktopDockView.h"
#import "MosaicDesktopGuestLaunchCoordinator.h"
#import "MosaicDesktopIconGridView.h"
#import "MosaicDesktopLayoutStore.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicGridController+ShortcutRouting.h"
#import "MosaicGridController.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsSidebarController.h"
#import "MosaicWorkspaceCoordinator.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kThemeKey = @"MOSAICTheme";
static NSString* const kReduceMotionKey = @"MOSAICReduceMotion";

static UIVisualEffect* MOSAICTopChromeEffect(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial];
}

static UIButtonConfiguration* MOSAICRoundGlassButtonConfiguration(NSString* symbol) {
    UIButtonConfiguration* configuration = nil;
    SEL glassSelector = NSSelectorFromString(@"glassButtonConfiguration");
    if ([UIButtonConfiguration respondsToSelector:glassSelector]) {
        typedef id (*Factory)(id, SEL);
        configuration = ((Factory)objc_msgSend)(UIButtonConfiguration.class, glassSelector);
    }
    if (configuration == nil) configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.baseForegroundColor = UIColor.labelColor;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(0, 0, 0, 0);
    return configuration;
}

@interface MosaicDesktopController () <
    MosaicDesktopDockViewDelegate,
    MosaicDesktopIconGridViewDelegate,
    MosaicDesktopWindowViewDelegate,
    MosaicGridControllerLaunchDelegate,
    UIGestureRecognizerDelegate>

@property(nonatomic, strong) MOSAICWallpaperView* wallpaperView;
@property(nonatomic, strong) MosaicDefaultWallpaperView* defaultWallpaperView;
@property(nonatomic, strong) MosaicDesktopIconGridView* desktopIconGrid;
@property(nonatomic, strong) UIVisualEffectView* menuBar;
@property(nonatomic, strong) UILabel* menuTitleLabel;
@property(nonatomic, strong) UILabel* activeContextLabel;
@property(nonatomic, strong) UILabel* clockLabel;
@property(nonatomic, strong) UIButton* accountButton;
@property(nonatomic, strong) NSTimer* clockTimer;

@property(nonatomic, strong) MosaicDesktopWindowView* libraryWindow;
@property(nonatomic, assign) BOOL libraryWindowVisible;
@property(nonatomic, strong) MosaicGridController* gridController;
@property(nonatomic, strong) UINavigationController* libraryNavigationController;

@property(nonatomic, strong) MosaicDesktopDockView* dockView;
@property(nonatomic, assign) BOOL dockVisible;
@property(nonatomic, assign) NSUInteger dockVisibilityGeneration;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockLeadingConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockTrailingConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockTopConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockBottomConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockWidthConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockHeightConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockCenterXConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* dockCenterYConstraint;

@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSValue*>* restoreFrames;
@property(nonatomic, assign) NSUInteger windowCascadeIndex;
@end

@interface MosaicDesktopController (MosaicWorkspaceAccess)
@property(nonatomic, strong, readonly) MosaicWorkspaceCoordinator* workspaceCoordinator;
@end

@implementation MosaicDesktopController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.guestWindows = [NSMutableDictionary dictionary];
    self.guestControllers = [NSMutableDictionary dictionary];
    self.restoreFrames = [NSMutableDictionary dictionary];
    self.libraryWindowVisible = NO;
    self.dockVisible = YES;

    [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
    [self buildWallpaper];
    [self buildDesktopIcons];
    [self buildMenuBar];
    [self buildLibraryWindow];
    [self buildDock];
    [self installDesktopGestures];
    [self applyAppearanceAnimated:NO];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(appearanceDidChange:)
                                               name:MOSAICDesktopAppearanceDidChangeNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(layoutDidChange:)
                                               name:MOSAICDesktopLayoutDidChangeNotification
                                             object:nil];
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
    self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.clockTimer invalidate];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    [self layoutDesktopIconGrid];
    if (self.libraryWindowVisible && CGRectIsEmpty(self.libraryWindow.frame)) {
        self.libraryWindow.frame = [self initialLibraryFrame];
    }

    // The menu bar and the optional guest menu strip are part of the desktop
    // chrome, not usable window space. Clamp every desktop window against the
    // effective work area on every layout pass so restored frames, rotation,
    // split-view changes and late menu-strip insertion cannot hide a title bar
    // beneath the chrome. Iterating the view hierarchy also covers system
    // windows (Files/Terminal) that are not in the guest dictionary.
    CGRect workArea = [self desktopWorkArea];
    for (UIView* view in self.view.subviews) {
        if (![view isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)view;
        if (window.isMinimized || window.isHidden) continue;
        if (window.isZoomed) {
            window.frame = workArea;
        } else {
            [window clampToDesktopBounds:workArea];
        }
    }
    [self keepChromeAboveWindows];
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

    self.defaultWallpaperView = [[MosaicDefaultWallpaperView alloc] initWithFrame:CGRectZero];
    self.defaultWallpaperView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.defaultWallpaperView];
    [NSLayoutConstraint activateConstraints:@[
        [self.defaultWallpaperView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.defaultWallpaperView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.defaultWallpaperView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.defaultWallpaperView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (void)buildDesktopIcons {
    self.desktopIconGrid = [[MosaicDesktopIconGridView alloc] initWithFrame:CGRectZero];
    self.desktopIconGrid.delegate = self;
    self.desktopIconGrid.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:self.desktopIconGrid];
}

- (void)buildMenuBar {
    self.menuBar = [[UIVisualEffectView alloc] initWithEffect:MOSAICTopChromeEffect()];
    self.menuBar.translatesAutoresizingMaskIntoConstraints = NO;
    self.menuBar.layer.cornerRadius = 20.0;
    self.menuBar.layer.cornerCurve = kCACornerCurveContinuous;
    self.menuBar.clipsToBounds = YES;
    [self.view addSubview:self.menuBar];

    UIStackView* left = [[UIStackView alloc] initWithFrame:CGRectZero];
    left.translatesAutoresizingMaskIntoConstraints = NO;
    left.axis = UILayoutConstraintAxisHorizontal;
    left.alignment = UIStackViewAlignmentCenter;
    left.spacing = 10.0;
    [self.menuBar.contentView addSubview:left];

    self.menuTitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.menuTitleLabel.text = MOSAICL(@"phone.mosaic");
    self.menuTitleLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightBold];
    self.menuTitleLabel.textColor = UIColor.labelColor;
    [left addArrangedSubview:self.menuTitleLabel];

    UIView* divider = [[UIView alloc] initWithFrame:CGRectZero];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    divider.backgroundColor = [UIColor.separatorColor colorWithAlphaComponent:0.55];
    [divider.widthAnchor constraintEqualToConstant:1.0].active = YES;
    [divider.heightAnchor constraintEqualToConstant:18.0].active = YES;
    [left addArrangedSubview:divider];

    self.activeContextLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.activeContextLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightMedium];
    self.activeContextLabel.textColor = UIColor.secondaryLabelColor;
    self.activeContextLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [left addArrangedSubview:self.activeContextLabel];

    UIStackView* right = [[UIStackView alloc] initWithFrame:CGRectZero];
    right.translatesAutoresizingMaskIntoConstraints = NO;
    right.axis = UILayoutConstraintAxisHorizontal;
    right.alignment = UIStackViewAlignmentCenter;
    right.spacing = 10.0;
    [self.menuBar.contentView addSubview:right];

    self.clockLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.clockLabel.font = [UIFont monospacedDigitSystemFontOfSize:12.5 weight:UIFontWeightMedium];
    self.clockLabel.textColor = UIColor.secondaryLabelColor;
    [right addArrangedSubview:self.clockLabel];

    self.accountButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.accountButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.accountButton.configuration = MOSAICRoundGlassButtonConfiguration(@"person.crop.circle.fill");
    self.accountButton.accessibilityLabel = MOSAICL(@"phone.mosaic_account");
    self.accountButton.accessibilityIdentifier = @"dev.mosaic.desktop.account";
    self.accountButton.layer.cornerRadius = 17.0;
    self.accountButton.clipsToBounds = YES;
    [self.accountButton addTarget:self action:@selector(accountTapped)
                 forControlEvents:UIControlEventPrimaryActionTriggered];
    [right addArrangedSubview:self.accountButton];
    [self.accountButton.widthAnchor constraintEqualToConstant:34.0].active = YES;
    [self.accountButton.heightAnchor constraintEqualToConstant:34.0].active = YES;

    [NSLayoutConstraint activateConstraints:@[
        [self.menuBar.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:6.0],
        [self.menuBar.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:14.0],
        [self.menuBar.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-14.0],
        [self.menuBar.heightAnchor constraintEqualToConstant:42.0],
        [left.leadingAnchor constraintEqualToAnchor:self.menuBar.contentView.leadingAnchor constant:14.0],
        [left.centerYAnchor constraintEqualToAnchor:self.menuBar.contentView.centerYAnchor],
        [left.trailingAnchor constraintLessThanOrEqualToAnchor:right.leadingAnchor constant:-16.0],
        [right.trailingAnchor constraintEqualToAnchor:self.menuBar.contentView.trailingAnchor constant:-5.0],
        [right.centerYAnchor constraintEqualToAnchor:self.menuBar.contentView.centerYAnchor],
    ]];
}

- (void)buildLibraryWindow {
    UIImage* libraryIcon = [UIImage systemImageNamed:@"square.grid.2x2.fill"];
    self.libraryWindow = [[MosaicDesktopWindowView alloc] initWithTitle:MOSAICL(@"common.applications") icon:libraryIcon];
    self.libraryWindow.delegate = self;
    self.libraryWindow.windowIdentifier = @"mosaic.library";
    self.libraryWindow.minimumWindowSize = CGSizeMake(520.0, 420.0);
    self.libraryWindow.hidden = YES;
    self.libraryWindow.alpha = 0.0;
    [self.view addSubview:self.libraryWindow];

    self.gridController = [[MosaicGridController alloc] init];
    self.gridController.launchDelegate = self;
    self.libraryNavigationController = [[UINavigationController alloc]
        initWithRootViewController:self.gridController];
    [self addChildViewController:self.libraryNavigationController];
    UIView* navigationView = self.libraryNavigationController.view;
    navigationView.frame = self.libraryWindow.contentView.bounds;
    navigationView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.libraryWindow.contentView addSubview:navigationView];
    [self.libraryNavigationController didMoveToParentViewController:self];
    [self.gridController loadViewIfNeeded];
    [self.gridController installMosaicShortcutNavigationItem];

    UINavigationBarAppearance* appearance = [[UINavigationBarAppearance alloc] init];
    [appearance configureWithTransparentBackground];
    appearance.backgroundEffect = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
    self.libraryNavigationController.navigationBar.standardAppearance = appearance;
    self.libraryNavigationController.navigationBar.scrollEdgeAppearance = appearance;
    self.libraryNavigationController.navigationBar.compactAppearance = appearance;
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
    for (NSNumber* edgeNumber in @[ @(UIRectEdgeLeft), @(UIRectEdgeRight), @(UIRectEdgeBottom) ]) {
        UIScreenEdgePanGestureRecognizer* gesture = [[UIScreenEdgePanGestureRecognizer alloc]
            initWithTarget:self action:@selector(screenEdgePan:)];
        gesture.edges = (UIRectEdge)edgeNumber.unsignedIntegerValue;
        gesture.delegate = self;
        [self.view addGestureRecognizer:gesture];
    }

    UITapGestureRecognizer* backgroundTap = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(backgroundTapped:)];
    backgroundTap.cancelsTouchesInView = NO;
    backgroundTap.delegate = self;
    [self.desktopIconGrid addGestureRecognizer:backgroundTap];

    UILongPressGestureRecognizer* customize = [[UILongPressGestureRecognizer alloc]
        initWithTarget:self action:@selector(backgroundLongPressed:)];
    customize.minimumPressDuration = 0.55;
    customize.delegate = self;
    [self.desktopIconGrid addGestureRecognizer:customize];
}

#pragma mark - Layout

- (CGRect)desktopWorkArea {
    CGRect safe = UIEdgeInsetsInsetRect(self.view.bounds, self.view.safeAreaInsets);
    safe.origin.y = CGRectGetMaxY(self.menuBar.frame) + 8.0;
    safe.size.height = MAX(0.0, CGRectGetMaxY(self.view.bounds) - self.view.safeAreaInsets.bottom - safe.origin.y);
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    if (appearance.dockLayoutMode == MOSAICDockLayoutModePinned && self.dockVisible) {
        if (appearance.dockEdge == MOSAICDockEdgeLeft) {
            safe.origin.x += 96.0;
            safe.size.width -= 96.0;
        } else if (appearance.dockEdge == MOSAICDockEdgeRight) {
            safe.size.width -= 96.0;
        } else {
            safe.size.height -= 96.0;
        }
    }
    return CGRectInset(safe, 10.0, 10.0);
}

- (void)layoutDesktopIconGrid {
    CGRect work = [self desktopWorkArea];
    self.desktopIconGrid.frame = work;
    [self.desktopIconGrid setNeedsLayout];
}

- (CGRect)initialLibraryFrame {
    CGRect work = [self desktopWorkArea];
    CGFloat width = MIN(work.size.width * 0.82, 980.0);
    CGFloat height = MIN(work.size.height * 0.84, 760.0);
    return CGRectMake(CGRectGetMidX(work) - width * 0.5,
                      CGRectGetMidY(work) - height * 0.5,
                      width, height);
}

- (CGRect)initialGuestFrame {
    CGRect work = [self desktopWorkArea];
    CGFloat width = MIN(MAX(560.0, work.size.width * 0.68), work.size.width);
    CGFloat height = MIN(MAX(420.0, work.size.height * 0.70), work.size.height);
    CGFloat cascade = (CGFloat)(self.windowCascadeIndex % 6) * 24.0;
    self.windowCascadeIndex += 1;
    CGRect frame = CGRectMake(CGRectGetMidX(work) - width * 0.5 + cascade,
                              CGRectGetMidY(work) - height * 0.5 + cascade,
                              width, height);
    if (CGRectGetMaxX(frame) > CGRectGetMaxX(work)) frame.origin.x = CGRectGetMaxX(work) - width;
    if (CGRectGetMaxY(frame) > CGRectGetMaxY(work)) frame.origin.y = CGRectGetMaxY(work) - height;
    return frame;
}

#pragma mark - Appearance / dock placement

- (void)appearanceDidChange:(NSNotification*)notification {
    (void)notification;
    [self.defaultWallpaperView refreshVisibility];
    [self applyAppearanceAnimated:YES];
}

- (void)layoutDidChange:(NSNotification*)notification {
    (void)notification;
    [self.desktopIconGrid reloadEntries];
    [self.dockView reloadApplications];
}

- (void)applyTheme {
    NSString* theme = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey] ?: @"Automatico";
    if ([theme isEqualToString:@"Chiaro"]) self.overrideUserInterfaceStyle = UIUserInterfaceStyleLight;
    else if ([theme isEqualToString:@"Scuro"]) self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    else self.overrideUserInterfaceStyle = UIUserInterfaceStyleUnspecified;
}

- (void)applyAppearanceAnimated:(BOOL)animated {
    [self applyTheme];
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    self.dockView.edge = appearance.dockEdge;
    [self installDockConstraintsForEdge:appearance.dockEdge];
    if (!appearance.dockAutoHide) self.dockVisible = YES;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
    void (^changes)(void) = ^{
        self.dockView.transform = self.dockVisible ? CGAffineTransformIdentity : [self hiddenDockTransform];
        self.dockView.alpha = self.dockVisible ? 1.0 : 0.0;
        self.dockView.userInteractionEnabled = self.dockVisible;
        [self layoutDesktopIconGrid];
        [self.view layoutIfNeeded];
    };
    if (animated && !reduceMotion) {
        [UIView animateWithDuration:0.26 delay:0 options:UIViewAnimationOptionBeginFromCurrentState
                         animations:changes completion:nil];
    } else {
        changes();
    }
    [self keepChromeAboveWindows];
}

- (void)deactivateDockConstraints {
    NSMutableArray<NSLayoutConstraint*>* active = [NSMutableArray array];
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
        if ([candidate isKindOfClass:NSLayoutConstraint.class]) [active addObject:candidate];
    }
    [NSLayoutConstraint deactivateConstraints:active];
    self.dockLeadingConstraint = nil; self.dockTrailingConstraint = nil;
    self.dockTopConstraint = nil; self.dockBottomConstraint = nil;
    self.dockWidthConstraint = nil; self.dockHeightConstraint = nil;
    self.dockCenterXConstraint = nil; self.dockCenterYConstraint = nil;
}

- (void)installDockConstraintsForEdge:(MOSAICDockEdge)edge {
    [self deactivateDockConstraints];
    if (edge == MOSAICDockEdgeBottom) {
        self.dockLeadingConstraint = [self.dockView.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:18.0];
        self.dockTrailingConstraint = [self.dockView.trailingAnchor constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-18.0];
        self.dockBottomConstraint = [self.dockView.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-12.0];
        self.dockHeightConstraint = [self.dockView.heightAnchor constraintEqualToConstant:80.0];
        self.dockCenterXConstraint = [self.dockView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor];
        [NSLayoutConstraint activateConstraints:@[ self.dockLeadingConstraint, self.dockTrailingConstraint,
            self.dockBottomConstraint, self.dockHeightConstraint, self.dockCenterXConstraint ]];
        return;
    }
    self.dockTopConstraint = [self.dockView.topAnchor constraintGreaterThanOrEqualToAnchor:self.menuBar.bottomAnchor constant:14.0];
    self.dockBottomConstraint = [self.dockView.bottomAnchor constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-18.0];
    self.dockWidthConstraint = [self.dockView.widthAnchor constraintEqualToConstant:80.0];
    self.dockCenterYConstraint = [self.dockView.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor constant:18.0];
    if (edge == MOSAICDockEdgeLeft) {
        self.dockLeadingConstraint = [self.dockView.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:12.0];
        [NSLayoutConstraint activateConstraints:@[ self.dockLeadingConstraint, self.dockTopConstraint,
            self.dockBottomConstraint, self.dockWidthConstraint, self.dockCenterYConstraint ]];
    } else {
        self.dockTrailingConstraint = [self.dockView.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-12.0];
        [NSLayoutConstraint activateConstraints:@[ self.dockTrailingConstraint, self.dockTopConstraint,
            self.dockBottomConstraint, self.dockWidthConstraint, self.dockCenterYConstraint ]];
    }
}

- (CGAffineTransform)hiddenDockTransform {
    MOSAICDockEdge edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    if (edge == MOSAICDockEdgeRight) return CGAffineTransformMakeTranslation(120.0, 0.0);
    if (edge == MOSAICDockEdgeBottom) return CGAffineTransformMakeTranslation(0.0, 120.0);
    return CGAffineTransformMakeTranslation(-120.0, 0.0);
}

- (void)keepChromeAboveWindows {
    [self.view bringSubviewToFront:self.menuBar];
    [self.view bringSubviewToFront:self.dockView];
}

#pragma mark - Dock visibility / desktop gestures

- (BOOL)edgeGestureMatchesPreference:(UIScreenEdgePanGestureRecognizer*)gesture {
    MOSAICDockEdge edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    return (edge == MOSAICDockEdgeLeft && gesture.edges == UIRectEdgeLeft) ||
           (edge == MOSAICDockEdgeRight && gesture.edges == UIRectEdgeRight) ||
           (edge == MOSAICDockEdgeBottom && gesture.edges == UIRectEdgeBottom);
}

- (void)screenEdgePan:(UIScreenEdgePanGestureRecognizer*)gesture {
    if ([self edgeGestureMatchesPreference:gesture] &&
        (gesture.state == UIGestureRecognizerStateBegan || gesture.state == UIGestureRecognizerStateChanged)) {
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
    if (outward && MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) [self hideDock];
}

- (void)backgroundTapped:(UITapGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateEnded) return;
    self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    if (MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) [self hideDock];
}

- (void)backgroundLongPressed:(UILongPressGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateBegan) return;
    MosaicDesktopCustomizeController* controller = [[MosaicDesktopCustomizeController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:controller];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    navigation.preferredContentSize = CGSizeMake(560.0, 620.0);
    [self presentViewController:navigation animated:YES completion:nil];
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
            MOSAICDesktopAppearance.sharedAppearance.dockAutoHide) [self hideDock];
    });
}

- (void)hideDock {
    if (!MOSAICDesktopAppearance.sharedAppearance.dockAutoHide || !self.dockVisible) return;
    self.dockVisibilityGeneration += 1;
    self.dockVisible = NO;
    [self applyAppearanceAnimated:YES];
}

#pragma mark - Library / guest windows

- (void)restoreLibraryWindow {
    if (CGRectIsEmpty(self.libraryWindow.frame)) self.libraryWindow.frame = [self initialLibraryFrame];
    self.libraryWindowVisible = YES;
    self.libraryWindow.minimized = NO;
    self.libraryWindow.hidden = NO;
    self.libraryWindow.alpha = 1.0;
    self.libraryWindow.transform = CGAffineTransformIdentity;
    [self desktopWindowDidRequestFocus:self.libraryWindow];
}

- (void)showConcurrentGuestUnavailableForEntry:(MOSAICLibraryEntry*)entry {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"ui.desktop_controller.multi_app_isolation_in_progress")
                         message:[NSString stringWithFormat:
            @"%@ può essere aperta quando il guest attivo viene terminato. Mosaic non avvia due applicazioni attraverso il namespace runner legacy condiviso: il supporto concorrente verrà abilitato solo quando launch, input e frame IPC useranno runner slot isolati.",
            entry.name]
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)launchEntryOnDesktop:(MOSAICLibraryEntry*)entry {
    [self launchEntryOnDesktop:entry arguments:@[]];
}

- (void)launchEntryOnDesktop:(MOSAICLibraryEntry*)entry arguments:(NSArray<NSString*>*)arguments {
    if (entry == nil) return;
    MosaicWorkspaceCoordinator* workspace = [self respondsToSelector:@selector(workspaceCoordinator)]
        ? self.workspaceCoordinator : nil;
    MosaicDesktopWindowView* existing = self.guestWindows[entry.entryID];
    if (existing != nil) {
        if (workspace != nil) {
            NSArray<NSString*>* components = [existing.spaceIdentifier componentsSeparatedByString:@"."];
            NSInteger existingSpace = components.count == 2
                ? components.lastObject.integerValue : workspace.currentSpaceIndex;
            if (existing.isZoomed) {
                // A fullscreen app owns its Space. Selecting its icon should
                // bring that Space forward rather than moving a fullscreen
                // window into the clicked desktop and breaking teardown.
                [workspace selectSpaceAtIndex:existingSpace];
            } else {
                // Normal app windows follow the desktop from which their icon
                // was activated, including when they were previously hidden
                // on another Space.
                [workspace moveWindow:existing toSpaceIndex:workspace.currentSpaceIndex];
            }
        }
        existing.minimized = NO;
        existing.hidden = NO;
        existing.alpha = 1.0;
        existing.transform = CGAffineTransformIdentity;
        [self.dockView setApplicationState:MOSAICDockApplicationStateRunning forEntryID:entry.entryID];
        [self desktopWindowDidRequestFocus:existing];
        return;
    }

    MosaicDesktopGuestLaunchCoordinator* coordinator = MosaicDesktopGuestLaunchCoordinator.sharedCoordinator;
    if (self.guestWindows.count > 0 && !coordinator.supportsConcurrentIsolatedGuests) {
        [self showConcurrentGuestUnavailableForEntry:entry];
        return;
    }

    self.activeContextLabel.text = MOSAICLF(@"ui.desktop_controller.preparing_format", entry.name);
    __weak __typeof__(self) weakSelf = self;
    [coordinator prepareControllerForEntry:entry
                                 arguments:arguments ?: @[]
                                completion:^(MosaicGuestConsoleController* controller, NSError* error) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        if (controller == nil) {
            self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
            UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"phone.launch_failed")
                                                                           message:error.localizedDescription ?: MOSAICL(@"ui.desktop_controller.unknown_error")
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }
        [self createGuestWindowForEntry:entry controller:controller];
    }];
}

- (void)openVirtualDocumentPath:(NSString*)virtualPath
  withApplicationBundleIdentifier:(NSString*)bundleIdentifier {
    if (virtualPath.length == 0 || bundleIdentifier.length == 0) return;
    MOSAICLibraryEntry* target = nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.bundleIdentifier isEqualToString:bundleIdentifier]) {
            target = entry;
            break;
        }
    }
    if (target == nil) {
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.desktop_controller.application_unavailable")
                             message:[NSString stringWithFormat:
                MOSAICL(@"ui.desktop_controller.import_application_first_format"), bundleIdentifier]
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    [self launchEntryOnDesktop:target arguments:@[virtualPath]];
}

- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller {
    MosaicWorkspaceCoordinator* workspace = [self respondsToSelector:@selector(workspaceCoordinator)]
        ? self.workspaceCoordinator : nil;
    UIImage* icon = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    MosaicDesktopWindowView* window = [[MosaicDesktopWindowView alloc] initWithTitle:entry.name icon:icon];
    window.delegate = self;
    window.representedEntryID = entry.entryID;
    window.windowIdentifier = [@"guest." stringByAppendingString:entry.entryID];
    window.minimumWindowSize = CGSizeMake(420.0, 320.0);
    if (workspace != nil) {
        window.spaceIdentifier = [NSString stringWithFormat:@"space.%ld",
                                  (long)workspace.currentSpaceIndex];
    }
    window.frame = [self initialGuestFrame];
    [self.view addSubview:window];

    [self addChildViewController:controller];
    [controller loadViewIfNeeded];
    UIView* duplicateClose = [self findViewWithAccessibilityLabel:MOSAICL(@"guest.console.close_guest_application") inView:controller.view];
    [duplicateClose removeFromSuperview];
    controller.view.frame = window.contentView.bounds;
    controller.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [window.contentView addSubview:controller.view];
    [controller didMoveToParentViewController:self];

    self.guestWindows[entry.entryID] = window;
    self.guestControllers[entry.entryID] = controller;
    [self.dockView setApplicationState:MOSAICDockApplicationStateRunning forEntryID:entry.entryID];
    self.activeContextLabel.text = entry.name;

    __weak __typeof__(self) weakSelf = self;
    controller.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        [MOSAICLibraryManager.sharedManager markLaunched:entry duration:result.duration];
        if (result.remainsRunning) {
            [self.dockView setApplicationState:MOSAICDockApplicationStateRunning forEntryID:entry.entryID];
            return;
        }

        [self.dockView setApplicationState:MOSAICDockApplicationStateIdle forEntryID:entry.entryID];
        [controller willMoveToParentViewController:nil];
        [controller.view removeFromSuperview];
        [controller removeFromParentViewController];
        [window removeFromSuperview];
        [self.guestControllers removeObjectForKey:entry.entryID];
        [self.guestWindows removeObjectForKey:entry.entryID];
        if ([self.activeContextLabel.text isEqualToString:entry.name]) self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    };
    [self desktopWindowDidRequestFocus:window];
}

- (nullable UIView*)findViewWithAccessibilityLabel:(NSString*)label inView:(UIView*)view {
    if ([view.accessibilityLabel isEqualToString:label]) return view;
    for (UIView* child in view.subviews) {
        UIView* match = [self findViewWithAccessibilityLabel:label inView:child];
        if (match != nil) return match;
    }
    return nil;
}

- (void)animateMinimizeWindow:(MosaicDesktopWindowView*)window {
    if (window.isMinimized) return;
    window.minimized = YES;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
    void (^changes)(void) = ^{
        window.alpha = 0.0;
        window.transform = CGAffineTransformMakeScale(0.88, 0.88);
    };
    void (^finish)(BOOL) = ^(BOOL finished) {
        (void)finished;
        window.hidden = YES;
    };
    if (reduceMotion) { changes(); finish(YES); }
    else [UIView animateWithDuration:0.18 animations:changes completion:finish];
}

- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window {
    [self.view bringSubviewToFront:window];
    [self keepChromeAboveWindows];
    if (window == self.libraryWindow) self.activeContextLabel.text = MOSAICL(@"settings.library.title");
    else if (window.representedEntryID.length > 0) {
        MOSAICLibraryEntry* entry = [self entryForID:window.representedEntryID];
        self.activeContextLabel.text = entry.name ?: MOSAICL(@"ui.desktop_controller.application_fallback");
    }
}

- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window {
    [self animateMinimizeWindow:window];
    if (window == self.libraryWindow) {
        self.libraryWindowVisible = NO;
        self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    } else if (window.representedEntryID.length > 0) {
        [self.dockView setApplicationState:MOSAICDockApplicationStateMinimized
                                forEntryID:window.representedEntryID];
        self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    }
    [self revealDock];
}

- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window {
    CGRect work = [self desktopWorkArea];
    if (!window.isZoomed) {
        self.restoreFrames[window.windowIdentifier] = [NSValue valueWithCGRect:window.frame];
        window.zoomed = YES;
        window.frame = work;
    } else {
        window.zoomed = NO;
        NSValue* stored = self.restoreFrames[window.windowIdentifier];
        window.frame = stored != nil ? stored.CGRectValue :
            (window == self.libraryWindow ? [self initialLibraryFrame] : [self initialGuestFrame]);
    }
    [self desktopWindowDidRequestFocus:window];
}

- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    // Until the AOT backend exposes a generation-bound terminate request, close
    // means closing the presentation safely, not killing an extension process.
    [self desktopWindowDidRequestMinimize:window];
}

#pragma mark - Library launch delegate

- (BOOL)gridController:(MosaicGridController*)controller
 didRequestLaunchEntry:(MOSAICLibraryEntry*)entry {
    (void)controller;
    [self launchEntryOnDesktop:entry];
    return YES;
}

#pragma mark - Dock / desktop icons

- (void)desktopIconGrid:(MosaicDesktopIconGridView*)grid didActivateEntry:(MOSAICLibraryEntry*)entry {
    (void)grid;
    [self launchEntryOnDesktop:entry];
}

- (void)desktopDock:(MosaicDesktopDockView*)dock didActivateEntry:(MOSAICLibraryEntry*)entry {
    (void)dock;
    [self launchEntryOnDesktop:entry];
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
    if (appearance.dockEdge == MOSAICDockEdgeLeft) appearance.dockEdge = MOSAICDockEdgeRight;
    else if (appearance.dockEdge == MOSAICDockEdgeRight) appearance.dockEdge = MOSAICDockEdgeBottom;
    else appearance.dockEdge = MOSAICDockEdgeLeft;
    [self revealDock];
}

#pragma mark - Account / settings / clock

- (void)accountTapped {
    MosaicAccountController* account = [[MosaicAccountController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:account];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    navigation.preferredContentSize = CGSizeMake(520.0, 540.0);
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)presentSettings {
    // Compatibility fallback for callers that do not run through the desktop
    // experience layer. The normal desktop path is the first-class
    // mosaic.system.settings window owned by MosaicDesktopExperienceController.
    MosaicSettingsWindowController* settings = [[MosaicSettingsWindowController alloc] init];
    settings.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:settings animated:YES completion:nil];
}

- (void)updateClock {
    static NSDateFormatter* formatter;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        formatter = [[NSDateFormatter alloc] init];
        formatter.dateFormat = @"EEE d MMM  HH:mm";
    });
    self.clockLabel.text = [formatter stringFromDate:NSDate.date];
}

- (void)libraryChanged:(NSNotification*)notification {
    (void)notification;
    [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
    [self.desktopIconGrid reloadEntries];
    [self.dockView reloadApplications];
}

#pragma mark - Public routing

- (MOSAICLibraryEntry*)entryForID:(NSString*)entryID {
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:entryID]) return entry;
    }
    return nil;
}

- (void)importExternalURLs:(NSArray<NSURL*>*)urls {
    [self restoreLibraryWindow];
    [self.gridController importExternalURLs:urls];
}

- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath {
    const char* documentValue = getenv("MOSAIC_AUTOTEST_DOCUMENT_PATH");
    NSString* documentPath = documentValue != NULL
        ? [NSString stringWithUTF8String:documentValue] : nil;
    if (importPath.length == 0 && bundleIdentifier.length > 0 && documentPath.length > 0) {
        [self openVirtualDocumentPath:documentPath
          withApplicationBundleIdentifier:bundleIdentifier];
        return;
    }
    [self.gridController runAutomationForBundleIdentifier:bundleIdentifier importPath:importPath];
}

- (BOOL)handleMosaicLaunchURL:(NSURL*)url {
    if (![url.scheme.lowercaseString isEqualToString:@"mosaic"] ||
        ![url.host.lowercaseString isEqualToString:@"launch"]) return NO;
    NSString* encoded = url.path.length > 1 ? [url.path substringFromIndex:1] : @"";
    NSString* entryID = [encoded stringByRemovingPercentEncoding] ?: encoded;
    MOSAICLibraryEntry* entry = [self entryForID:entryID];
    if (entry == nil) return NO;
    [self launchEntryOnDesktop:entry];
    return YES;
}

#pragma mark - Gesture delegate

- (BOOL)viewIsInsideControl:(UIView*)view {
    UIView* current = view;
    while (current != nil && current != self.desktopIconGrid) {
        if ([current isKindOfClass:UIControl.class]) return YES;
        current = current.superview;
    }
    return NO;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer shouldReceiveTouch:(UITouch*)touch {
    if ([gestureRecognizer isKindOfClass:UITapGestureRecognizer.class] ||
        [gestureRecognizer isKindOfClass:UILongPressGestureRecognizer.class]) {
        return [touch.view isDescendantOfView:self.desktopIconGrid] && ![self viewIsInsideControl:touch.view];
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END
