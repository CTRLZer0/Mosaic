/*
 * Mosaic — iPhone mobile shell.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: phone-first home, fullscreen stage, system-app dock and app switcher.
 * Changelog:
 * - 2026-08-29: separate phone Home membership and reserve a dedicated Mosaic navigation region.
 * - 2026-08-29: use compact Files navigation and harden fullscreen guest presentation.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicPhoneController.h"

#import <objc/message.h>

#include <math.h>

#import "MosaicAccountController.h"
#import "MosaicDefaultWallpaperView.h"
#import "MosaicDesktopAppearance.h"
#import "MosaicDesktopGuestLaunchCoordinator.h"
#import "MosaicDesktopLayoutStore.h"
#import "MosaicGridController.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicPhoneFilesController.h"
#import "MosaicPhoneHomeStore.h"
#import "MosaicSettingsSidebarController.h"
#import "MosaicSystemTerminalController.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kPhoneHome = @"home";
static NSString* const kPhoneLibrary = @"library";
static NSString* const kPhoneFiles = @"files";
static NSString* const kPhoneTerminal = @"terminal";
static NSString* const kPhoneGuestPrefix = @"guest.";

static UIVisualEffect* MosaicPhoneMaterial(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial];
}

@interface MosaicPhoneAppCell : UICollectionViewCell
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* titleLabel;
@end

@implementation MosaicPhoneAppCell
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    _iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    _iconView.translatesAutoresizingMaskIntoConstraints = NO;
    _iconView.contentMode = UIViewContentModeScaleAspectFill;
    _iconView.clipsToBounds = YES;
    _iconView.layer.cornerRadius = 15.0;
    _iconView.layer.cornerCurve = kCACornerCurveContinuous;
    _iconView.layer.shadowColor = UIColor.blackColor.CGColor;
    _iconView.layer.shadowOpacity = 0.25;
    _iconView.layer.shadowRadius = 8.0;
    _iconView.layer.shadowOffset = CGSizeMake(0, 4);
    [self.contentView addSubview:_iconView];

    _titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    _titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _titleLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightSemibold];
    _titleLabel.textColor = UIColor.whiteColor;
    _titleLabel.textAlignment = NSTextAlignmentCenter;
    _titleLabel.numberOfLines = 2;
    _titleLabel.layer.shadowColor = UIColor.blackColor.CGColor;
    _titleLabel.layer.shadowOpacity = 0.75;
    _titleLabel.layer.shadowRadius = 2.0;
    [self.contentView addSubview:_titleLabel];

    [NSLayoutConstraint activateConstraints:@[
        [_iconView.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:2.0],
        [_iconView.centerXAnchor constraintEqualToAnchor:self.contentView.centerXAnchor],
        [_iconView.widthAnchor constraintEqualToConstant:62.0],
        [_iconView.heightAnchor constraintEqualToConstant:62.0],
        [_titleLabel.topAnchor constraintEqualToAnchor:_iconView.bottomAnchor constant:6.0],
        [_titleLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor],
        [_titleLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor],
    ]];
    return self;
}
- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    [UIView animateWithDuration:0.10 animations:^{
        self.transform = highlighted ? CGAffineTransformMakeScale(0.92, 0.92)
                                     : CGAffineTransformIdentity;
    }];
}
@end

@interface MosaicPhoneSwitcherController : UIViewController
- (instancetype)initWithSurfaces:(NSArray<NSDictionary*>*)surfaces
                       selection:(void (^)(NSString* identifier))selection;
@end

@interface MosaicPhoneSwitcherController ()
@property(nonatomic, copy) NSArray<NSDictionary*>* surfaces;
@property(nonatomic, copy) void (^selection)(NSString* identifier);
@end

@implementation MosaicPhoneSwitcherController
- (instancetype)initWithSurfaces:(NSArray<NSDictionary*>*)surfaces
                       selection:(void (^)(NSString*))selection {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _surfaces = [surfaces copy];
        _selection = [selection copy];
        self.modalPresentationStyle = UIModalPresentationOverFullScreen;
        self.modalTransitionStyle = UIModalTransitionStyleCrossDissolve;
    }
    return self;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    UIVisualEffectView* blur = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemChromeMaterialDark]];
    blur.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:blur];

    UILabel* heading = [[UILabel alloc] initWithFrame:CGRectZero];
    heading.translatesAutoresizingMaskIntoConstraints = NO;
    heading.text = MOSAICL(@"phone.mosaic");
    heading.textColor = UIColor.whiteColor;
    heading.font = [UIFont systemFontOfSize:28.0 weight:UIFontWeightBold];
    [blur.contentView addSubview:heading];

    UIButton* close = [UIButton buttonWithType:UIButtonTypeSystem];
    close.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* closeConfig = [UIButtonConfiguration filledButtonConfiguration];
    closeConfig.image = [UIImage systemImageNamed:@"xmark"];
    closeConfig.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    close.configuration = closeConfig;
    [close addTarget:self action:@selector(closeTapped) forControlEvents:UIControlEventPrimaryActionTriggered];
    [blur.contentView addSubview:close];

    UIScrollView* scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.alwaysBounceVertical = YES;
    [blur.contentView addSubview:scroll];

    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 12.0;
    [scroll addSubview:stack];

    [self.surfaces enumerateObjectsUsingBlock:^(NSDictionary* descriptor, NSUInteger index, BOOL* stop) {
        (void)stop;
        UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
        button.translatesAutoresizingMaskIntoConstraints = NO;
        button.tag = (NSInteger)index;
        UIButtonConfiguration* configuration = [UIButtonConfiguration tintedButtonConfiguration];
        configuration.title = descriptor[@"title"] ?: @"Mosaic";
        configuration.subtitle = descriptor[@"subtitle"] ?: @"";
        configuration.image = [UIImage systemImageNamed:descriptor[@"symbol"] ?: @"app"];
        configuration.imagePadding = 14.0;
        configuration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
        configuration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
        configuration.contentInsets = NSDirectionalEdgeInsetsMake(18, 18, 18, 18);
        button.configuration = configuration;
        [button.heightAnchor constraintGreaterThanOrEqualToConstant:82.0].active = YES;
        [button addTarget:self action:@selector(surfaceTapped:) forControlEvents:UIControlEventPrimaryActionTriggered];
        [stack addArrangedSubview:button];
    }];

    UIPanGestureRecognizer* pan = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(dismissPan:)];
    [self.view addGestureRecognizer:pan];

    [NSLayoutConstraint activateConstraints:@[
        [blur.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [blur.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [blur.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [blur.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [heading.topAnchor constraintEqualToAnchor:blur.contentView.safeAreaLayoutGuide.topAnchor constant:22.0],
        [heading.leadingAnchor constraintEqualToAnchor:blur.contentView.leadingAnchor constant:22.0],
        [close.centerYAnchor constraintEqualToAnchor:heading.centerYAnchor],
        [close.trailingAnchor constraintEqualToAnchor:blur.contentView.trailingAnchor constant:-20.0],
        [close.widthAnchor constraintEqualToConstant:38.0],
        [close.heightAnchor constraintEqualToConstant:38.0],
        [scroll.topAnchor constraintEqualToAnchor:heading.bottomAnchor constant:20.0],
        [scroll.leadingAnchor constraintEqualToAnchor:blur.contentView.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:blur.contentView.trailingAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:blur.contentView.bottomAnchor],
        [stack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:4.0],
        [stack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-28.0],
        [stack.leadingAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.leadingAnchor constant:18.0],
        [stack.trailingAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.trailingAnchor constant:-18.0],
    ]];
}
- (void)surfaceTapped:(UIButton*)button {
    if (button.tag < 0 || button.tag >= (NSInteger)self.surfaces.count) return;
    NSString* identifier = self.surfaces[(NSUInteger)button.tag][@"id"];
    if (identifier.length == 0) return;
    void (^selection)(NSString*) = self.selection;
    [self dismissViewControllerAnimated:YES completion:^{ if (selection) selection(identifier); }];
}
- (void)closeTapped { [self dismissViewControllerAnimated:YES completion:nil]; }
- (void)dismissPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded &&
        [gesture velocityInView:self.view].y > 700.0) [self closeTapped];
}
@end

@interface MosaicPhoneController () <UICollectionViewDataSource, UICollectionViewDelegate,
                                     MosaicGridControllerLaunchDelegate>
@property(nonatomic, strong) MOSAICWallpaperView* wallpaperView;
@property(nonatomic, strong) MosaicDefaultWallpaperView* defaultWallpaperView;
@property(nonatomic, strong) UIVisualEffectView* headerView;
@property(nonatomic, strong) UILabel* headerTitle;
@property(nonatomic, strong) UICollectionView* homeCollectionView;
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* homeEntries;
@property(nonatomic, strong) UIVisualEffectView* dockView;
@property(nonatomic, strong) UIStackView* dockStack;
@property(nonatomic, strong) UIView* stageView;
@property(nonatomic, strong) UIVisualEffectView* navigationPill;
@property(nonatomic, strong) UILabel* navigationTitle;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* surfaceControllers;
@property(nonatomic, copy) NSString* activeSurfaceIdentifier;
@property(nonatomic, strong, nullable) MosaicGridController* libraryController;
@property(nonatomic, strong, nullable) MosaicGuestConsoleController* activeGuestController;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* activeGuestEntry;
@property(nonatomic, assign) BOOL guestPreparing;
@end

@implementation MosaicPhoneController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.surfaceControllers = [NSMutableDictionary dictionary];
    self.activeSurfaceIdentifier = kPhoneHome;
    [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
    [MosaicPhoneHomeStore.sharedStore reconcileWithLibrary];
    [self buildBackdrop];
    [self buildHeader];
    [self buildHome];
    [self buildDock];
    [self buildStage];
    [self buildNavigationPill];
    [self reloadHomeEntries];
    [self showHomeAnimated:NO];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(libraryDidChange:)
                                               name:UIApplicationWillEnterForegroundNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(layoutDidChange:)
                                               name:MOSAICDesktopLayoutDidChangeNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(phoneHomeDidChange:)
                                               name:MOSAICPhoneHomeDidChangeNotification object:nil];
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (UIButton*)chromeButton:(NSString*)symbol action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.baseForegroundColor = UIColor.labelColor;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    button.configuration = configuration;
    [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    [button.widthAnchor constraintEqualToConstant:38.0].active = YES;
    [button.heightAnchor constraintEqualToConstant:38.0].active = YES;
    return button;
}

- (void)buildBackdrop {
    self.wallpaperView = [[MOSAICWallpaperView alloc] initWithFrame:CGRectZero];
    self.defaultWallpaperView = [[MosaicDefaultWallpaperView alloc] initWithFrame:CGRectZero];
    for (UIView* view in @[self.wallpaperView, self.defaultWallpaperView]) {
        view.translatesAutoresizingMaskIntoConstraints = NO;
        [self.view addSubview:view];
        [NSLayoutConstraint activateConstraints:@[
            [view.topAnchor constraintEqualToAnchor:self.view.topAnchor],
            [view.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
            [view.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
            [view.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        ]];
    }
}

- (void)buildHeader {
    self.headerView = [[UIVisualEffectView alloc] initWithEffect:MosaicPhoneMaterial()];
    self.headerView.translatesAutoresizingMaskIntoConstraints = NO;
    self.headerView.layer.cornerRadius = 18.0;
    self.headerView.layer.cornerCurve = kCACornerCurveContinuous;
    self.headerView.clipsToBounds = YES;
    [self.view addSubview:self.headerView];

    self.headerTitle = [[UILabel alloc] initWithFrame:CGRectZero];
    self.headerTitle.translatesAutoresizingMaskIntoConstraints = NO;
    self.headerTitle.text = @"Mosaic";
    self.headerTitle.font = [UIFont systemFontOfSize:17.0 weight:UIFontWeightBold];
    [self.headerView.contentView addSubview:self.headerTitle];

    UIButton* settings = [self chromeButton:@"gearshape.fill" action:@selector(settingsTapped)];
    UIButton* account = [self chromeButton:@"person.crop.circle.fill" action:@selector(accountTapped)];
    settings.accessibilityLabel = MOSAICL(@"phone.mosaic_settings");
    account.accessibilityLabel = MOSAICL(@"phone.mosaic_account");
    [self.headerView.contentView addSubview:settings];
    [self.headerView.contentView addSubview:account];

    [NSLayoutConstraint activateConstraints:@[
        [self.headerView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:8.0],
        [self.headerView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:12.0],
        [self.headerView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-12.0],
        [self.headerView.heightAnchor constraintEqualToConstant:48.0],
        [self.headerTitle.leadingAnchor constraintEqualToAnchor:self.headerView.contentView.leadingAnchor constant:16.0],
        [self.headerTitle.centerYAnchor constraintEqualToAnchor:self.headerView.contentView.centerYAnchor],
        [account.trailingAnchor constraintEqualToAnchor:self.headerView.contentView.trailingAnchor constant:-6.0],
        [account.centerYAnchor constraintEqualToAnchor:self.headerView.contentView.centerYAnchor],
        [settings.trailingAnchor constraintEqualToAnchor:account.leadingAnchor constant:-4.0],
        [settings.centerYAnchor constraintEqualToAnchor:self.headerView.contentView.centerYAnchor],
    ]];
}

- (void)buildHome {
    UICollectionViewFlowLayout* layout = [[UICollectionViewFlowLayout alloc] init];
    layout.itemSize = CGSizeMake(82.0, 94.0);
    layout.minimumInteritemSpacing = 8.0;
    layout.minimumLineSpacing = 16.0;
    layout.sectionInset = UIEdgeInsetsMake(18, 12, 18, 12);
    self.homeCollectionView = [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:layout];
    self.homeCollectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.homeCollectionView.backgroundColor = UIColor.clearColor;
    self.homeCollectionView.dataSource = self;
    self.homeCollectionView.delegate = self;
    self.homeCollectionView.alwaysBounceVertical = YES;
    [self.homeCollectionView registerClass:MosaicPhoneAppCell.class forCellWithReuseIdentifier:@"phone-app"];
    [self.view addSubview:self.homeCollectionView];
}

- (UIButton*)dockButton:(NSString*)symbol label:(NSString*)label action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.preferredSymbolConfigurationForImage = [UIImageSymbolConfiguration
        configurationWithPointSize:22.0 weight:UIImageSymbolWeightMedium];
    configuration.baseForegroundColor = UIColor.labelColor;
    button.configuration = configuration;
    button.accessibilityLabel = label;
    [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    [button.widthAnchor constraintEqualToConstant:48.0].active = YES;
    [button.heightAnchor constraintEqualToConstant:48.0].active = YES;
    return button;
}

- (void)buildDock {
    self.dockView = [[UIVisualEffectView alloc] initWithEffect:MosaicPhoneMaterial()];
    self.dockView.translatesAutoresizingMaskIntoConstraints = NO;
    self.dockView.layer.cornerRadius = 27.0;
    self.dockView.layer.cornerCurve = kCACornerCurveContinuous;
    self.dockView.clipsToBounds = YES;
    [self.view addSubview:self.dockView];

    self.dockStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.dockStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.dockStack.axis = UILayoutConstraintAxisHorizontal;
    self.dockStack.distribution = UIStackViewDistributionEqualSpacing;
    self.dockStack.alignment = UIStackViewAlignmentCenter;
    [self.dockView.contentView addSubview:self.dockStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.dockView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [self.dockView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-18.0],
        [self.dockView.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-8.0],
        [self.dockView.heightAnchor constraintEqualToConstant:68.0],
        [self.dockStack.leadingAnchor constraintEqualToAnchor:self.dockView.contentView.leadingAnchor constant:12.0],
        [self.dockStack.trailingAnchor constraintEqualToAnchor:self.dockView.contentView.trailingAnchor constant:-12.0],
        [self.dockStack.topAnchor constraintEqualToAnchor:self.dockView.contentView.topAnchor constant:6.0],
        [self.dockStack.bottomAnchor constraintEqualToAnchor:self.dockView.contentView.bottomAnchor constant:-6.0],
        [self.homeCollectionView.topAnchor constraintEqualToAnchor:self.headerView.bottomAnchor constant:8.0],
        [self.homeCollectionView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.homeCollectionView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.homeCollectionView.bottomAnchor constraintEqualToAnchor:self.dockView.topAnchor constant:-8.0],
    ]];
}

- (void)buildStage {
    self.stageView = [[UIView alloc] initWithFrame:CGRectZero];
    self.stageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.stageView.backgroundColor = UIColor.systemBackgroundColor;
    self.stageView.hidden = YES;
    [self.view addSubview:self.stageView];
    [NSLayoutConstraint activateConstraints:@[
        [self.stageView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.stageView.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-62.0],
        [self.stageView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.stageView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (void)buildNavigationPill {
    self.navigationPill = [[UIVisualEffectView alloc] initWithEffect:MosaicPhoneMaterial()];
    self.navigationPill.translatesAutoresizingMaskIntoConstraints = NO;
    self.navigationPill.layer.cornerRadius = 21.0;
    self.navigationPill.layer.cornerCurve = kCACornerCurveContinuous;
    self.navigationPill.clipsToBounds = YES;
    self.navigationPill.hidden = YES;
    [self.view addSubview:self.navigationPill];

    UIButton* home = [self chromeButton:@"circle.grid.2x2.fill" action:@selector(homeTapped)];
    UIButton* switcher = [self chromeButton:@"rectangle.stack.fill" action:@selector(switcherTapped)];
    home.accessibilityLabel = MOSAICL(@"phone.mosaic_home");
    switcher.accessibilityLabel = MOSAICL(@"phone.app_switcher_mosaic");
    [self.navigationPill.contentView addSubview:home];
    [self.navigationPill.contentView addSubview:switcher];

    self.navigationTitle = [[UILabel alloc] initWithFrame:CGRectZero];
    self.navigationTitle.translatesAutoresizingMaskIntoConstraints = NO;
    self.navigationTitle.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.navigationTitle.textAlignment = NSTextAlignmentCenter;
    self.navigationTitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.navigationPill.contentView addSubview:self.navigationTitle];

    [self.navigationPill addGestureRecognizer:[[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(navigationPillPan:)]];

    [NSLayoutConstraint activateConstraints:@[
        [self.navigationPill.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.navigationPill.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-8.0],
        [self.navigationPill.widthAnchor constraintLessThanOrEqualToAnchor:self.view.widthAnchor constant:-32.0],
        [self.navigationPill.widthAnchor constraintGreaterThanOrEqualToConstant:250.0],
        [self.navigationPill.heightAnchor constraintEqualToConstant:48.0],
        [home.leadingAnchor constraintEqualToAnchor:self.navigationPill.contentView.leadingAnchor constant:5.0],
        [home.centerYAnchor constraintEqualToAnchor:self.navigationPill.contentView.centerYAnchor],
        [switcher.trailingAnchor constraintEqualToAnchor:self.navigationPill.contentView.trailingAnchor constant:-5.0],
        [switcher.centerYAnchor constraintEqualToAnchor:self.navigationPill.contentView.centerYAnchor],
        [self.navigationTitle.leadingAnchor constraintEqualToAnchor:home.trailingAnchor constant:4.0],
        [self.navigationTitle.trailingAnchor constraintEqualToAnchor:switcher.leadingAnchor constant:-4.0],
        [self.navigationTitle.centerYAnchor constraintEqualToAnchor:self.navigationPill.contentView.centerYAnchor],
    ]];
}

- (void)reloadHomeEntries {
    self.homeEntries = MosaicPhoneHomeStore.sharedStore.homeEntries;
    [self.homeCollectionView reloadData];
    [self rebuildDock];
}

- (void)rebuildDock {
    for (UIView* view in self.dockStack.arrangedSubviews.copy) {
        [self.dockStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    [self.dockStack addArrangedSubview:[self dockButton:@"square.grid.2x2.fill" label:MOSAICL(@"settings.library.title") action:@selector(libraryTapped)]];
    [self.dockStack addArrangedSubview:[self dockButton:@"folder.fill" label:MOSAICL(@"system_app.files") action:@selector(filesTapped)]];
    [self.dockStack addArrangedSubview:[self dockButton:@"terminal.fill" label:MOSAICL(@"system_app.terminal") action:@selector(terminalTapped)]];

    MOSAICLibraryEntry* pinned = MOSAICDesktopLayoutStore.sharedStore.pinnedDockEntries.firstObject;
    if (pinned == nil) return;
    UIButton* app = [UIButton buttonWithType:UIButtonTypeCustom];
    app.translatesAutoresizingMaskIntoConstraints = NO;
    [app setImage:[MOSAICLibraryManager.sharedManager iconForEntry:pinned] forState:UIControlStateNormal];
    app.imageView.contentMode = UIViewContentModeScaleAspectFill;
    app.imageView.layer.cornerRadius = 11.0;
    app.imageView.clipsToBounds = YES;
    app.accessibilityLabel = pinned.name;
    app.accessibilityIdentifier = pinned.entryID;
    [app addTarget:self action:@selector(pinnedDockAppTapped:) forControlEvents:UIControlEventPrimaryActionTriggered];
    [app.widthAnchor constraintEqualToConstant:48.0].active = YES;
    [app.heightAnchor constraintEqualToConstant:48.0].active = YES;
    [self.dockStack addArrangedSubview:app];
}

- (NSInteger)collectionView:(UICollectionView*)collectionView numberOfItemsInSection:(NSInteger)section {
    (void)collectionView; (void)section;
    return (NSInteger)self.homeEntries.count;
}
- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicPhoneAppCell* cell = [collectionView dequeueReusableCellWithReuseIdentifier:@"phone-app" forIndexPath:indexPath];
    MOSAICLibraryEntry* entry = self.homeEntries[(NSUInteger)indexPath.item];
    cell.iconView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    cell.titleLabel.text = entry.name;
    cell.accessibilityLabel = entry.name;
    return cell;
}
- (void)collectionView:(UICollectionView*)collectionView didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    [self launchEntry:self.homeEntries[(NSUInteger)indexPath.item]];
}
- (UIContextMenuConfiguration* _Nullable)collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath point:(CGPoint)point {
    (void)collectionView; (void)point;
    MOSAICLibraryEntry* entry = self.homeEntries[(NSUInteger)indexPath.item];
    return [UIContextMenuConfiguration configurationWithIdentifier:entry.entryID previewProvider:nil
        actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        MOSAICDesktopLayoutStore* dockStore = MOSAICDesktopLayoutStore.sharedStore;
        MosaicPhoneHomeStore* homeStore = MosaicPhoneHomeStore.sharedStore;
        BOOL pinned = [dockStore isEntryPinnedToDock:entry];
        UIAction* pin = [UIAction actionWithTitle:pinned ? MOSAICL(@"desktop.customize.remove_from_dock") : MOSAICL(@"desktop.customize.add_to_dock")
            image:[UIImage systemImageNamed:pinned ? @"pin.slash" : @"pin"] identifier:nil
            handler:^(__kindof UIAction* action) { (void)action; [dockStore setEntry:entry pinnedToDock:!pinned]; }];
        UIAction* removeHome = [UIAction actionWithTitle:MOSAICL(@"phone.remove_from_home")
            image:[UIImage systemImageNamed:@"minus.circle"] identifier:nil
            handler:^(__kindof UIAction* action) { (void)action; [homeStore setEntry:entry onHome:NO]; }];
        return [UIMenu menuWithChildren:@[pin, removeHome]];
    }];
}

- (void)showHomeAnimated:(BOOL)animated {
    self.activeSurfaceIdentifier = kPhoneHome;
    self.stageView.hidden = YES;
    self.navigationPill.hidden = YES;
    self.headerView.hidden = NO;
    self.homeCollectionView.hidden = NO;
    self.dockView.hidden = NO;
    if (animated) {
        self.homeCollectionView.alpha = 0.0;
        [UIView animateWithDuration:0.18 animations:^{ self.homeCollectionView.alpha = 1.0; }];
    }
}

- (void)displayController:(UIViewController*)controller identifier:(NSString*)identifier title:(NSString*)title {
    if (controller == nil || identifier.length == 0) return;
    for (UIViewController* existing in self.surfaceControllers.allValues) {
        if (existing.isViewLoaded) existing.view.hidden = YES;
    }
    if (controller.parentViewController != self) {
        [self addChildViewController:controller];
        [controller loadViewIfNeeded];
        controller.view.frame = self.stageView.bounds;
        controller.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        [self.stageView addSubview:controller.view];
        [controller didMoveToParentViewController:self];
    }
    controller.view.frame = self.stageView.bounds;
    self.surfaceControllers[identifier] = controller;
    controller.view.hidden = NO;
    self.activeSurfaceIdentifier = identifier;
    self.stageView.hidden = NO;
    self.headerView.hidden = YES;
    self.homeCollectionView.hidden = YES;
    self.dockView.hidden = YES;
    self.navigationTitle.text = title.length > 0 ? title : @"Mosaic";
    self.navigationPill.hidden = NO;
    [self.view bringSubviewToFront:self.navigationPill];
}

- (MosaicGridController*)ensureLibraryController {
    if (self.libraryController != nil) return self.libraryController;
    MosaicGridController* grid = [[MosaicGridController alloc] init];
    grid.launchDelegate = self;
    self.libraryController = grid;
    self.surfaceControllers[kPhoneLibrary] = [[UINavigationController alloc] initWithRootViewController:grid];
    return grid;
}
- (void)showLibrary {
    [self ensureLibraryController];
    [self displayController:self.surfaceControllers[kPhoneLibrary] identifier:kPhoneLibrary title:MOSAICL(@"settings.library.title")];
}
- (void)showFiles {
    UIViewController* controller = self.surfaceControllers[kPhoneFiles];
    if (controller == nil) {
        controller = [[UINavigationController alloc] initWithRootViewController:
            [[MosaicPhoneFilesController alloc] initWithVirtualPath:@"/Files"]];
        self.surfaceControllers[kPhoneFiles] = controller;
    }
    [self displayController:controller identifier:kPhoneFiles title:MOSAICL(@"system_app.files")];
}
- (void)showTerminal {
    UIViewController* controller = self.surfaceControllers[kPhoneTerminal];
    if (controller == nil) {
        controller = [[MosaicSystemTerminalController alloc] init];
        self.surfaceControllers[kPhoneTerminal] = controller;
    }
    [self displayController:controller identifier:kPhoneTerminal title:MOSAICL(@"system_app.terminal")];
}

- (nullable UIView*)findViewWithAccessibilityLabel:(NSString*)label inView:(UIView*)view {
    if ([view.accessibilityLabel isEqualToString:label]) return view;
    for (UIView* child in view.subviews) {
        UIView* found = [self findViewWithAccessibilityLabel:label inView:child];
        if (found != nil) return found;
    }
    return nil;
}

- (void)launchEntry:(MOSAICLibraryEntry*)entry {
    if (entry == nil || self.guestPreparing) return;
    NSString* identifier = [kPhoneGuestPrefix stringByAppendingString:entry.entryID];
    if (self.activeGuestController != nil && [self.activeGuestEntry.entryID isEqualToString:entry.entryID]) {
        [self displayController:self.activeGuestController identifier:identifier title:entry.name];
        return;
    }
    if (self.activeGuestController != nil &&
        !MosaicDesktopGuestLaunchCoordinator.sharedCoordinator.supportsConcurrentIsolatedGuests) {
        UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"phone.guest_already_active")
            message:MOSAICL(@"phone.mosaic_keeps_the_current_guest_isolated_a_seco")
            preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    self.guestPreparing = YES;
    self.headerTitle.text = MOSAICLF(@"phone.preparing_format", entry.name);
    __weak __typeof__(self) weakSelf = self;
    [MosaicDesktopGuestLaunchCoordinator.sharedCoordinator prepareControllerForEntry:entry
        completion:^(MosaicGuestConsoleController* controller, NSError* error) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        self.guestPreparing = NO;
        self.headerTitle.text = MOSAICL(@"phone.mosaic");
        if (controller == nil) {
            UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"phone.launch_failed")
                message:error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error") preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }

        self.activeGuestController = controller;
        self.activeGuestEntry = entry;
        self.surfaceControllers[identifier] = controller;
        [controller loadViewIfNeeded];
        [[self findViewWithAccessibilityLabel:MOSAICL(@"guest.console.close_guest_application") inView:controller.view] removeFromSuperview];

        __weak MosaicGuestConsoleController* weakController = controller;
        controller.completionHandler = ^(MOSAICGuestLaunchResult* result) {
            __strong __typeof__(weakSelf) self = weakSelf;
            MosaicGuestConsoleController* liveController = weakController;
            if (self == nil || liveController == nil) return;
            [MOSAICLibraryManager.sharedManager markLaunched:entry duration:result.duration];
            if (result.remainsRunning) return;
            [liveController willMoveToParentViewController:nil];
            [liveController.view removeFromSuperview];
            [liveController removeFromParentViewController];
            [self.surfaceControllers removeObjectForKey:identifier];
            if (self.activeGuestController == liveController) {
                self.activeGuestController = nil;
                self.activeGuestEntry = nil;
            }
            if ([self.activeSurfaceIdentifier isEqualToString:identifier]) [self showHomeAnimated:YES];
        };
        [self displayController:controller identifier:identifier title:entry.name];
    }];
}

- (BOOL)gridController:(MosaicGridController*)controller didRequestLaunchEntry:(MOSAICLibraryEntry*)entry {
    (void)controller;
    [self launchEntry:entry];
    return YES;
}

- (BOOL)gridControllerDidRequestSettings:(MosaicGridController*)controller {
    (void)controller;
    [self settingsTapped];
    return YES;
}

- (NSArray<NSDictionary*>*)switcherSurfaces {
    NSMutableArray<NSDictionary*>* result = [NSMutableArray arrayWithObject:@{
        @"id": kPhoneHome, @"title": MOSAICL(@"phone.home"), @"subtitle": MOSAICL(@"phone.mosaic"), @"symbol": @"circle.grid.2x2.fill"
    }];
    if (self.activeGuestEntry != nil) {
        [result addObject:@{
            @"id": [kPhoneGuestPrefix stringByAppendingString:self.activeGuestEntry.entryID],
            @"title": self.activeGuestEntry.name ?: MOSAICL(@"ui.guest_console.guest"),
            @"subtitle": MOSAICL(@"phone.active_macos_application"), @"symbol": @"macwindow"
        }];
    }
    [result addObjectsFromArray:@[
        @{@"id": kPhoneLibrary, @"title": MOSAICL(@"settings.library.title"), @"subtitle": MOSAICL(@"phone.imported_applications"), @"symbol": @"square.grid.2x2.fill"},
        @{@"id": kPhoneFiles, @"title": MOSAICL(@"system_app.files"), @"subtitle": MOSAICL(@"phone.virtual_filesystem_mosaic"), @"symbol": @"folder.fill"},
        @{@"id": kPhoneTerminal, @"title": MOSAICL(@"system_app.terminal"), @"subtitle": MOSAICL(@"phone.native_commandruntime"), @"symbol": @"terminal.fill"},
    ]];
    return result;
}

- (void)activateSurfaceIdentifier:(NSString*)identifier {
    if ([identifier isEqualToString:kPhoneHome]) { [self showHomeAnimated:YES]; return; }
    if ([identifier isEqualToString:kPhoneLibrary]) { [self showLibrary]; return; }
    if ([identifier isEqualToString:kPhoneFiles]) { [self showFiles]; return; }
    if ([identifier isEqualToString:kPhoneTerminal]) { [self showTerminal]; return; }
    if ([identifier hasPrefix:kPhoneGuestPrefix] && self.activeGuestController != nil) {
        [self displayController:self.activeGuestController identifier:identifier title:self.activeGuestEntry.name ?: MOSAICL(@"ui.guest_console.guest")];
    }
}

- (void)switcherTapped {
    __weak __typeof__(self) weakSelf = self;
    MosaicPhoneSwitcherController* controller = [[MosaicPhoneSwitcherController alloc]
        initWithSurfaces:[self switcherSurfaces] selection:^(NSString* identifier) {
            [weakSelf activateSurfaceIdentifier:identifier];
        }];
    [self presentViewController:controller animated:YES completion:nil];
}

- (void)navigationPillPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateEnded) return;
    CGPoint velocity = [gesture velocityInView:self.navigationPill];
    if (velocity.y < -650.0) { [self switcherTapped]; return; }
    if (fabs(velocity.x) < 500.0) return;
    NSArray<NSDictionary*>* surfaces = [self switcherSurfaces];
    NSInteger current = 0;
    for (NSUInteger i = 0; i < surfaces.count; ++i) {
        if ([surfaces[i][@"id"] isEqualToString:self.activeSurfaceIdentifier]) {
            current = (NSInteger)i;
            break;
        }
    }
    NSInteger offset = velocity.x < 0.0 ? 1 : -1;
    NSInteger next = (current + offset + (NSInteger)surfaces.count) % (NSInteger)surfaces.count;
    [self activateSurfaceIdentifier:surfaces[(NSUInteger)next][@"id"]];
}

- (void)homeTapped { [self showHomeAnimated:YES]; }
- (void)libraryTapped { [self showLibrary]; }
- (void)filesTapped { [self showFiles]; }
- (void)terminalTapped { [self showTerminal]; }
- (void)pinnedDockAppTapped:(UIButton*)button {
    MOSAICLibraryEntry* entry = [self entryForID:button.accessibilityIdentifier];
    if (entry != nil) [self launchEntry:entry];
}
- (void)accountTapped {
    UINavigationController* navigation = [[UINavigationController alloc]
        initWithRootViewController:[[MosaicAccountController alloc] init]];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    [self presentViewController:navigation animated:YES completion:nil];
}
- (void)settingsTapped {
    UINavigationController* navigation = [[UINavigationController alloc]
        initWithRootViewController:[[MosaicSettingsSidebarController alloc] init]];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:navigation animated:YES completion:nil];
}

- (nullable MOSAICLibraryEntry*)entryForID:(NSString*)entryID {
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:entryID]) return entry;
    }
    return nil;
}
- (void)importExternalURLs:(NSArray<NSURL*>*)urls {
    [self showLibrary];
    [[self ensureLibraryController] importExternalURLs:urls];
}
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier importPath:(nullable NSString*)importPath {
    [self showLibrary];
    [[self ensureLibraryController] runAutomationForBundleIdentifier:bundleIdentifier importPath:importPath];
}
- (BOOL)handleMosaicLaunchURL:(NSURL*)url {
    if (![url.scheme.lowercaseString isEqualToString:@"mosaic"] ||
        ![url.host.lowercaseString isEqualToString:@"launch"]) return NO;
    NSString* encoded = url.path.length > 1 ? [url.path substringFromIndex:1] : @"";
    MOSAICLibraryEntry* entry = [self entryForID:[encoded stringByRemovingPercentEncoding] ?: encoded];
    if (entry == nil) return NO;
    [self launchEntry:entry];
    return YES;
}
- (void)libraryDidChange:(NSNotification*)notification {
    (void)notification;
    [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
    [MosaicPhoneHomeStore.sharedStore reconcileWithLibrary];
    [self reloadHomeEntries];
}
- (void)layoutDidChange:(NSNotification*)notification {
    (void)notification;
    [self rebuildDock];
}
- (void)phoneHomeDidChange:(NSNotification*)notification {
    (void)notification;
    [self reloadHomeEntries];
}

@end

NS_ASSUME_NONNULL_END
