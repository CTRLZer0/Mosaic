/*
 * Mosaic — settings sidebar routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: fixed-column desktop Settings shell with an independent sidebar and
 *         category-local content controllers.
 * Changelog:
 * - 2026-09-04: use a Retina hairline body divider aligned with the title-bar split.
 * - 2026-09-04: micro-refine search, hero borders, icon depth and sidebar typography.
 * - 2026-09-04: lock the desktop sidebar to a fixed macOS-style column and remove split-view sliding.
 * - 2026-09-04: refine the macOS System Settings-inspired sidebar and detail header.
 * - 2026-08-31: restore the Credits category in the settings sidebar.
 */
#import "MosaicSettingsSidebarController.h"

#import "MosaicAccountController.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicAppearanceSettingsController.h"
#import "MosaicDeviceLabSettingsController.h"
#import "MosaicDiagnosticsController.h"
#import "MosaicLibrarySettingsController.h"
#import "MosaicLogOverviewController.h"
#import "MosaicLocalization.h"
#import "MosaicPerformanceSettingsController.h"
#import "MosaicPhoneHomeEditorController.h"
#import "MosaicResponsiveSettingsController.h"
#import "MosaicRuntimeSettingsController.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsIconStyle.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicVisualRole.h"
#import "MosaicStorageSettingsController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kRouteGeneral = @"general";
static NSString* const kRouteAccount = @"account";
static NSString* const kRouteAppearance = @"appearance";
static NSString* const kRoutePhoneHome = @"phone-home";
static NSString* const kRouteLibrary = @"library";
static NSString* const kRouteExecution = @"execution";
static NSString* const kRouteRuntime = @"runtime";
static NSString* const kRouteCompatibility = @"compatibility";
static NSString* const kRouteStorage = @"storage";
static NSString* const kRouteLogs = @"logs";
static NSString* const kRouteDiagnostics = @"diagnostics";
static NSString* const kRoutePerformance = @"performance";
static NSString* const kRouteDeviceLab = @"device-lab";
static NSString* const kRouteDeveloper = @"developer";
static NSString* const kRouteCredits = @"credits";

static UIColor* MOSAICSettingsSidebarBackground(void) {
    return [UIColor colorWithDynamicProvider:^UIColor* (UITraitCollection* traits) {
        return traits.userInterfaceStyle == UIUserInterfaceStyleDark
            ? [UIColor colorWithRed:0.090 green:0.102 blue:0.112 alpha:1.0]
            : [UIColor colorWithRed:0.945 green:0.950 blue:0.955 alpha:1.0];
    }];
}

static UIColor* MOSAICSettingsDetailBackground(void) {
    return [UIColor colorWithDynamicProvider:^UIColor* (UITraitCollection* traits) {
        return traits.userInterfaceStyle == UIUserInterfaceStyleDark
            ? [UIColor colorWithRed:0.125 green:0.139 blue:0.149 alpha:1.0]
            : [UIColor colorWithRed:0.925 green:0.930 blue:0.936 alpha:1.0];
    }];
}


static UIColor* MOSAICSettingsSelectionColor(void) {
    return [UIColor colorWithDynamicProvider:^UIColor* (UITraitCollection* traits) {
        return traits.userInterfaceStyle == UIUserInterfaceStyleDark
            ? [UIColor colorWithRed:0.035 green:0.365 blue:0.820 alpha:1.0]
            : [UIColor colorWithRed:0.020 green:0.390 blue:0.885 alpha:1.0];
    }];
}

static UIColor* MOSAICSettingsCardBackground(void) {
    return [UIColor colorWithDynamicProvider:^UIColor* (UITraitCollection* traits) {
        return traits.userInterfaceStyle == UIUserInterfaceStyleDark
            ? [UIColor colorWithRed:0.166 green:0.180 blue:0.190 alpha:1.0]
            : UIColor.secondarySystemGroupedBackgroundColor;
    }];
}

static NSDictionary* MOSAICSettingsItem(NSString* title,
                                        NSString* symbol,
                                        NSString* route,
                                        NSString* summary,
                                        UIColor* color) {
    return @{ @"title" : title, @"icon" : symbol, @"route" : route,
              @"summary" : summary, @"color" : color };
}

static NSDictionary* MOSAICSettingsProminentItem(NSString* title,
                                                 NSString* subtitle,
                                                 NSString* symbol,
                                                 NSString* route,
                                                 NSString* summary,
                                                 UIColor* color) {
    NSMutableDictionary* item = [MOSAICSettingsItem(title, symbol, route, summary, color) mutableCopy];
    item[@"subtitle"] = subtitle;
    item[@"prominent"] = @YES;
    return item;
}

static UIImage* MOSAICSettingsSidebarIcon(NSString* symbolName, UIColor* accentColor) {
    CGSize size = MOSAICAppleSettingsIconTileSize();
    return MOSAICSettingsStyledIcon(symbolName, accentColor, size, MOSAICAppleSettingsIconSymbolSize());
}

static UIImage* MOSAICSettingsAccountIcon(void) {
    const CGSize size = { 42.0, 42.0 };
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:size];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* rendererContext) {
        CGContextRef context = rendererContext.CGContext;
        UIBezierPath* circle = [UIBezierPath bezierPathWithOvalInRect:CGRectMake(1.0, 1.0, 40.0, 40.0)];
        [circle addClip];
        NSArray* colors = @[ (id)[UIColor colorWithRed:0.20 green:0.56 blue:0.98 alpha:1.0].CGColor,
                             (id)[UIColor colorWithRed:0.18 green:0.34 blue:0.82 alpha:1.0].CGColor ];
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGGradientRef gradient = CGGradientCreateWithColors(space, (__bridge CFArrayRef)colors, NULL);
        CGContextDrawLinearGradient(context, gradient, CGPointMake(0.0, 0.0),
                                    CGPointMake(size.width, size.height), 0);
        CGGradientRelease(gradient);
        CGColorSpaceRelease(space);
        UIImageSymbolConfiguration* cfg =
            [UIImageSymbolConfiguration configurationWithPointSize:23.0 weight:UIImageSymbolWeightRegular];
        UIImage* image = [[[UIImage systemImageNamed:@"person.fill"] imageByApplyingSymbolConfiguration:cfg]
            imageWithTintColor:UIColor.whiteColor renderingMode:UIImageRenderingModeAlwaysOriginal];
        CGSize d = image.size;
        CGFloat fit = MIN(24.0 / MAX(d.width, 1.0), 24.0 / MAX(d.height, 1.0));
        CGSize fd = CGSizeMake(d.width * fit, d.height * fit);
        [image drawInRect:CGRectMake((size.width - fd.width) * 0.5,
                                     (size.height - fd.height) * 0.5 + 1.0, fd.width, fd.height)];
        [[UIColor colorWithWhite:1.0 alpha:0.34] setStroke];
        circle.lineWidth = 1.0;
        [circle stroke];
    }];
}

static UIImage* MOSAICSettingsHeroIcon(NSString* symbolName, UIColor* accentColor) {
    return MOSAICSettingsStyledIcon(symbolName, accentColor, CGSizeMake(70.0, 70.0), 38.0);
}

@class MosaicSettingsSidebarController;
@protocol MosaicSettingsSidebarDelegate <NSObject>
- (void)settingsSidebar:(MosaicSettingsSidebarController*)sidebar
         didSelectItem:(NSDictionary*)item;
@end

@interface MosaicSettingsDetailContainerController : UIViewController
- (instancetype)initWithContentController:(UIViewController*)contentController
                                     item:(NSDictionary*)item;
@end

@interface MosaicSettingsDetailContainerController ()
@property(nonatomic, strong) UIViewController* contentController;
@property(nonatomic, copy) NSDictionary* item;
@end

@implementation MosaicSettingsDetailContainerController

- (instancetype)initWithContentController:(UIViewController*)contentController
                                     item:(NSDictionary*)item {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _contentController = contentController;
        _item = [item copy];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"";
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    self.view.backgroundColor = MOSAICSettingsDetailBackground();
    self.view.mosaicVisualRole = MosaicVisualRoleSettingsDetail;

    UIView* hero = [[UIView alloc] initWithFrame:CGRectZero];
    hero.translatesAutoresizingMaskIntoConstraints = NO;
    hero.backgroundColor = MOSAICSettingsCardBackground();
    hero.mosaicVisualRole = MosaicVisualRoleSettingsHero;
    MOSAICAppleApplyContinuousCorner(hero.layer, MOSAICAppleRadiusWindow());
    hero.layer.borderWidth = 0.6;
    hero.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.30].CGColor;
    [self.view addSubview:hero];

    UIColor* accent = self.item[@"color"] ?: UIColor.systemBlueColor;
    UIImageView* icon = [[UIImageView alloc]
        initWithImage:MOSAICSettingsHeroIcon(self.item[@"icon"], accent)];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.contentMode = UIViewContentModeScaleAspectFit;
    icon.mosaicVisualRole = MosaicVisualRoleSettingsHeroIcon;
    icon.mosaicVisualMetadata = @{ @"symbolName" : self.item[@"icon"] ?: @"gearshape" };
    icon.layer.shadowColor = UIColor.blackColor.CGColor;
    icon.layer.shadowOpacity = MOSAICCurrentSettingsIconStyle() == MOSAICSettingsIconStyleColorful ? 0.16 : 0.0;
    icon.layer.shadowRadius = 4.0;
    icon.layer.shadowOffset = CGSizeMake(0.0, 2.0);
    [hero addSubview:icon];

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = self.item[@"title"];
    title.font = MOSAICAppleFontHeroTitle();
    title.textAlignment = NSTextAlignmentCenter;
    title.textColor = UIColor.labelColor;
    title.mosaicVisualRole = MosaicVisualRoleDisplayTitle;
    [hero addSubview:title];

    UILabel* summary = [[UILabel alloc] initWithFrame:CGRectZero];
    summary.translatesAutoresizingMaskIntoConstraints = NO;
    summary.text = self.item[@"summary"];
    summary.font = MOSAICAppleFontBody();
    summary.textColor = UIColor.secondaryLabelColor;
    summary.textAlignment = NSTextAlignmentCenter;
    summary.numberOfLines = 2;
    summary.mosaicVisualRole = MosaicVisualRoleEditorialText;
    [hero addSubview:summary];

    [self addChildViewController:self.contentController];
    UIView* content = self.contentController.view;
    content.translatesAutoresizingMaskIntoConstraints = NO;
    content.backgroundColor = UIColor.clearColor;
    [self.view addSubview:content];
    [self.contentController didMoveToParentViewController:self];

    if ([self.contentController isKindOfClass:UITableViewController.class]) {
        UITableView* table = ((UITableViewController*)self.contentController).tableView;
        table.backgroundColor = UIColor.clearColor;
        table.cellLayoutMarginsFollowReadableWidth = YES;
        table.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.45];
        if (@available(iOS 15.0, *)) table.sectionHeaderTopPadding = 8.0;
    }

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    NSLayoutConstraint* heroReadableWidth =
        [hero.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-32.0];
    heroReadableWidth.priority = UILayoutPriorityDefaultHigh;
    NSLayoutConstraint* contentReadableWidth =
        [content.widthAnchor constraintEqualToAnchor:self.view.widthAnchor];
    contentReadableWidth.priority = UILayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
        [hero.topAnchor constraintEqualToAnchor:safe.topAnchor constant:14.0],
        [hero.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [hero.widthAnchor constraintLessThanOrEqualToConstant:760.0],
        heroReadableWidth,
        [hero.heightAnchor constraintEqualToConstant:182.0],

        [icon.topAnchor constraintEqualToAnchor:hero.topAnchor constant:18.0],
        [icon.centerXAnchor constraintEqualToAnchor:hero.centerXAnchor],
        [icon.widthAnchor constraintEqualToConstant:70.0],
        [icon.heightAnchor constraintEqualToConstant:70.0],

        [title.topAnchor constraintEqualToAnchor:icon.bottomAnchor constant:9.0],
        [title.centerXAnchor constraintEqualToAnchor:hero.centerXAnchor],
        [summary.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:3.0],
        [summary.leadingAnchor constraintGreaterThanOrEqualToAnchor:hero.leadingAnchor constant:24.0],
        [summary.trailingAnchor constraintLessThanOrEqualToAnchor:hero.trailingAnchor constant:-24.0],
        [summary.centerXAnchor constraintEqualToAnchor:hero.centerXAnchor],

        [content.topAnchor constraintEqualToAnchor:hero.bottomAnchor constant:2.0],
        [content.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [content.widthAnchor constraintLessThanOrEqualToConstant:840.0],
        contentReadableWidth,
        [content.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
}


- (void)applyMacControlTreatmentInView:(UIView*)view {
    if ([view isKindOfClass:UISwitch.class]) {
        UISwitch* control = (UISwitch*)view;
        control.transform = CGAffineTransformMakeScale(MOSAICAppleCompactControlScale(), MOSAICAppleCompactControlScale());
        control.onTintColor = UIColor.systemBlueColor;
    } else if ([view isKindOfClass:UISegmentedControl.class]) {
        view.transform = CGAffineTransformMakeScale(1.0, MOSAICAppleCompactControlScale());
    } else if ([view isKindOfClass:UISlider.class]) {
        view.transform = CGAffineTransformMakeScale(1.0, MOSAICAppleCompactControlScale());
    }
    for (UIView* child in view.subviews) [self applyMacControlTreatmentInView:child];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    [self applyMacControlTreatmentInView:self.contentController.view];
}

@end

@interface MosaicSettingsSidebarController ()
@property(nonatomic, weak, nullable) id<MosaicSettingsSidebarDelegate> delegate;
@property(nonatomic, strong) NSArray<NSArray<NSDictionary*>*>* allSections;
@property(nonatomic, strong) NSArray<NSArray<NSDictionary*>*>* visibleSections;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* stackDetails;
@property(nonatomic, copy, nullable) NSString* selectedRoute;
@property(nonatomic, strong) UILabel* emptySearchLabel;
@property(nonatomic, copy) NSString* activeSearchText;
- (void)applySearchText:(NSString*)searchText;
- (void)rebuildLocalizedSections;
- (nullable NSDictionary*)itemForRoute:(NSString*)route;
@end

@implementation MosaicSettingsSidebarController

- (instancetype)init {
    UICollectionLayoutListConfiguration* listConfig =
        [[UICollectionLayoutListConfiguration alloc]
            initWithAppearance:UICollectionLayoutListAppearanceSidebar];
    listConfig.showsSeparators = NO;
    listConfig.headerMode = UICollectionLayoutListHeaderModeNone;
    UICollectionViewCompositionalLayout* layout =
        [UICollectionViewCompositionalLayout layoutWithListConfiguration:listConfig];
    UICollectionViewCompositionalLayoutConfiguration* layoutConfiguration =
        [[UICollectionViewCompositionalLayoutConfiguration alloc] init];
    layoutConfiguration.interSectionSpacing = 11.0;
    layout.configuration = layoutConfiguration;
    self = [super initWithCollectionViewLayout:layout];
    if (self) _stackDetails = [NSMutableDictionary dictionary];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"";
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(settingsIconStyleChanged:)
                                               name:MOSAICSettingsIconStyleDidChangeNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(languageDidChange:)
                                               name:MOSAICLanguageDidChangeNotification
                                             object:nil];
    self.collectionView.backgroundColor = UIColor.clearColor;
    self.collectionView.mosaicVisualRole = MosaicVisualRoleSettingsSidebar;
    self.collectionView.alwaysBounceHorizontal = NO;
    self.collectionView.directionalLockEnabled = YES;
    self.collectionView.showsHorizontalScrollIndicator = NO;
    self.collectionView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    self.collectionView.contentInset = UIEdgeInsetsMake(4.0, 8.0, 14.0, 8.0);
    self.collectionView.verticalScrollIndicatorInsets = UIEdgeInsetsMake(4.0, 0.0, 8.0, 0.0);
    [self.collectionView registerClass:UICollectionViewListCell.class
            forCellWithReuseIdentifier:@"SidebarCell"];

    self.emptySearchLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.emptySearchLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptySearchLabel.text = MOSAICL(@"common.no_results");
    self.emptySearchLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightMedium];
    self.emptySearchLabel.textColor = UIColor.tertiaryLabelColor;
    self.emptySearchLabel.textAlignment = NSTextAlignmentCenter;
    self.emptySearchLabel.hidden = YES;
    [self.view addSubview:self.emptySearchLabel];
    [NSLayoutConstraint activateConstraints:@[
        [self.emptySearchLabel.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.emptySearchLabel.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:24.0],
        [self.emptySearchLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.view.leadingAnchor constant:16.0],
        [self.emptySearchLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.view.trailingAnchor constant:-16.0],
    ]];

    [self rebuildLocalizedSections];
}

- (void)rebuildLocalizedSections {
    NSArray* account = @[
        MOSAICSettingsProminentItem(MOSAICL(@"settings.account.title"), MOSAICL(@"settings.account.subtitle"),
            @"person.crop.circle.fill", kRouteAccount,
            MOSAICL(@"settings.account.summary"), UIColor.systemBlueColor),
    ];

    NSMutableArray<NSDictionary*>* general = [@[
        MOSAICSettingsItem(MOSAICL(@"settings.general.title"), @"gearshape", kRouteGeneral,
                           MOSAICL(@"settings.general.summary"), UIColor.systemGrayColor),
        MOSAICSettingsItem(MOSAICL(@"settings.appearance.title"), @"paintbrush", kRouteAppearance,
                           MOSAICL(@"settings.appearance.summary"), UIColor.systemPurpleColor),
    ] mutableCopy];
    if (UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPhone) {
        [general addObject:MOSAICSettingsItem(MOSAICL(@"settings.phone_home.title"), @"apps.iphone", kRoutePhoneHome,
            MOSAICL(@"settings.phone_home.summary"), UIColor.systemCyanColor)];
    }

    NSArray* runtime = @[
        MOSAICSettingsItem(MOSAICL(@"settings.library.title"), @"square.grid.2x2", kRouteLibrary,
                           MOSAICL(@"settings.library.summary"), UIColor.systemIndigoColor),
        MOSAICSettingsItem(MOSAICL(@"settings.execution.title"), @"cpu", kRouteExecution,
                           MOSAICL(@"settings.execution.summary"), UIColor.systemOrangeColor),
        MOSAICSettingsItem(MOSAICL(@"settings.runtime.title"), @"shippingbox", kRouteRuntime,
                           MOSAICL(@"settings.runtime.summary"), UIColor.systemBlueColor),
        MOSAICSettingsItem(MOSAICL(@"settings.compatibility.title"), @"checkmark.shield", kRouteCompatibility,
                           MOSAICL(@"settings.compatibility.summary"), UIColor.systemGreenColor),
        MOSAICSettingsItem(MOSAICL(@"settings.storage.title"), @"internaldrive", kRouteStorage,
                           MOSAICL(@"settings.storage.summary"), UIColor.systemGray2Color),
    ];

    NSArray* tools = @[
        MOSAICSettingsItem(MOSAICL(@"settings.logs.title"), @"doc.text", kRouteLogs,
                           MOSAICL(@"settings.logs.summary"), UIColor.systemTealColor),
        MOSAICSettingsItem(MOSAICL(@"settings.diagnostics.title"), @"stethoscope", kRouteDiagnostics,
                           MOSAICL(@"settings.diagnostics.summary"), UIColor.systemRedColor),
        MOSAICSettingsItem(MOSAICL(@"settings.performance.title"), @"gauge.with.dots.needle.50percent", kRoutePerformance,
                           MOSAICL(@"settings.performance.summary"), UIColor.systemGreenColor),
        MOSAICSettingsItem(MOSAICL(@"settings.device_lab.title"), @"ipad.and.iphone", kRouteDeviceLab,
                           MOSAICL(@"settings.device_lab.summary"), UIColor.systemCyanColor),
        MOSAICSettingsItem(MOSAICL(@"settings.developer.title"), @"hammer", kRouteDeveloper,
                           MOSAICL(@"settings.developer.summary"), UIColor.systemOrangeColor),
        MOSAICSettingsItem(MOSAICL(@"settings.credits.title"), @"heart", kRouteCredits,
                           MOSAICL(@"settings.credits.summary"), UIColor.systemPinkColor),
    ];
    NSMutableArray<NSDictionary*>* categories = [general mutableCopy];
    [categories addObjectsFromArray:runtime];
    [categories addObjectsFromArray:tools];
    self.allSections = @[ account, categories ];
    self.visibleSections = self.allSections;
    [self applySearchText:self.activeSearchText ?: @""];
}

- (void)languageDidChange:(NSNotification*)notification {
    (void)notification;
    self.emptySearchLabel.text = MOSAICL(@"common.no_results");
    [self.stackDetails removeAllObjects];
    [self rebuildLocalizedSections];
    [self.collectionView reloadData];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)settingsIconStyleChanged:(NSNotification*)notification {
    (void)notification;
    [self.stackDetails removeAllObjects];
    [self.collectionView reloadData];
}

- (void)scrollViewDidScroll:(UIScrollView*)scrollView {
    if (scrollView == self.collectionView) {
        CGFloat lockedX = -scrollView.adjustedContentInset.left;
        if (fabs(scrollView.contentOffset.x - lockedX) > 0.25) {
            CGPoint offset = scrollView.contentOffset;
            offset.x = lockedX;
            scrollView.contentOffset = offset;
        }
    }
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self.collectionView reloadData];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (self.delegate != nil && self.selectedRoute.length == 0) {
        [self selectRoute:kRouteGeneral notifyDelegate:YES];
    }
}

- (BOOL)usesStackNavigation {
    return self.delegate == nil;
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    return (NSInteger)self.visibleSections.count;
}

- (NSInteger)collectionView:(UICollectionView*)collectionView
     numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    if (section >= self.visibleSections.count) return 0;
    return (NSInteger)self.visibleSections[section].count;
}

- (NSDictionary*)itemAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section >= self.visibleSections.count) return @{};
    NSArray* section = self.visibleSections[indexPath.section];
    if (indexPath.item >= section.count) return @{};
    return section[indexPath.item];
}

- (NSIndexPath* _Nullable)indexPathForRoute:(NSString*)route {
    for (NSUInteger section = 0; section < self.visibleSections.count; ++section) {
        NSArray<NSDictionary*>* items = self.visibleSections[section];
        for (NSUInteger row = 0; row < items.count; ++row) {
            if ([items[row][@"route"] isEqualToString:route]) {
                return [NSIndexPath indexPathForItem:row inSection:section];
            }
        }
    }
    return nil;
}

- (nullable NSDictionary*)itemForRoute:(NSString*)route {
    for (NSArray<NSDictionary*>* section in self.allSections) {
        for (NSDictionary* item in section) {
            if ([item[@"route"] isEqualToString:route]) return item;
        }
    }
    return nil;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    UICollectionViewListCell* cell = (UICollectionViewListCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:@"SidebarCell" forIndexPath:indexPath];
    NSDictionary* item = [self itemAtIndexPath:indexPath];
    BOOL prominent = [item[@"prominent"] boolValue];
    UIImage* tile = prominent ? MOSAICSettingsAccountIcon()
                               : MOSAICSettingsSidebarIcon(item[@"icon"], item[@"color"]);

    cell.mosaicVisualRole = MosaicVisualRoleSettingsRow;
    cell.mosaicVisualMetadata = @{ @"symbolName" : item[@"icon"] ?: @"gearshape" };
    cell.configurationUpdateHandler = ^(UICollectionViewListCell* listCell,
                                        UICellConfigurationState* state) {
        UIListContentConfiguration* content = prominent
            ? [UIListContentConfiguration subtitleCellConfiguration]
            : [UIListContentConfiguration sidebarCellConfiguration];
        content.text = item[@"title"];
        content.secondaryText = prominent ? item[@"subtitle"] : nil;
        content.textProperties.font = [UIFont systemFontOfSize:prominent ? 15.0 : 14.5
            weight:state.isSelected ? UIFontWeightSemibold : UIFontWeightRegular];
        content.textProperties.color = state.isSelected ? UIColor.whiteColor : UIColor.labelColor;
        content.secondaryTextProperties.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
        content.secondaryTextProperties.color = state.isSelected
            ? [UIColor.whiteColor colorWithAlphaComponent:0.76]
            : UIColor.secondaryLabelColor;
        content.image = tile;
        content.imageProperties.reservedLayoutSize = prominent ? CGSizeMake(46.0, 46.0) : CGSizeMake(31.0, 31.0);
        content.imageToTextPadding = prominent ? 11.0 : 8.0;
        content.textToSecondaryTextVerticalPadding = prominent ? 1.0 : 0.0;
        content.directionalLayoutMargins = prominent
            ? NSDirectionalEdgeInsetsMake(8.0, 10.0, 9.0, 10.0)
            : NSDirectionalEdgeInsetsMake(6.5, 10.0, 6.5, 10.0);
        listCell.contentConfiguration = content;

        UIBackgroundConfiguration* background = [UIBackgroundConfiguration clearConfiguration];
        background.cornerRadius = MOSAICAppleRadiusCompact();
        if (state.isSelected) {
            background.backgroundColor = MOSAICSettingsSelectionColor();
        } else if (state.isHighlighted || state.isFocused) {
            background.backgroundColor = [UIColor.tertiarySystemFillColor colorWithAlphaComponent:0.85];
        } else {
            background.backgroundColor = UIColor.clearColor;
        }
        listCell.backgroundConfiguration = background;
        MosaicApplyActivePresentationVisualStyleToView(listCell);
    };
    [cell setNeedsUpdateConfiguration];
    cell.accessories = [self usesStackNavigation]
        ? @[ [[UICellAccessoryDisclosureIndicator alloc] init] ] : @[];
    cell.accessibilityLabel = item[@"title"];
    return cell;
}

- (UIViewController*)makeControllerForRoute:(NSString*)route {
    if ([route isEqualToString:kRouteAccount]) return [[MosaicAccountController alloc] init];
    if ([route isEqualToString:kRouteAppearance]) return [[MosaicAppearanceSettingsController alloc] init];
    if ([route isEqualToString:kRoutePhoneHome]) return [[MosaicPhoneHomeEditorController alloc] init];
    if ([route isEqualToString:kRouteLibrary]) return [[MosaicLibrarySettingsController alloc] init];
    if ([route isEqualToString:kRouteRuntime]) return [[MosaicRuntimeSettingsController alloc] init];
    if ([route isEqualToString:kRouteStorage]) {
        return [[MosaicStorageSettingsController alloc] initWithMode:MOSAICStorageSettingsModeStorage];
    }
    if ([route isEqualToString:kRouteExecution]) {
        return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeExecution];
    }
    if ([route isEqualToString:kRouteCompatibility]) {
        return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeCompatibility];
    }
    if ([route isEqualToString:kRoutePerformance]) return [[MosaicPerformanceSettingsController alloc] init];
    if ([route isEqualToString:kRouteDeviceLab]) return [[MosaicDeviceLabSettingsController alloc] init];
    if ([route isEqualToString:kRouteDeveloper]) {
        return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeDeveloper];
    }
    if ([route isEqualToString:kRouteCredits]) {
        return [[MosaicSettingsController alloc] initWithCategory:MOSAICSettingsCategoryCredits];
    }
    if ([route isEqualToString:kRouteLogs]) return [[MosaicLogOverviewController alloc] init];
    if ([route isEqualToString:kRouteDiagnostics]) return [[MosaicDiagnosticsController alloc] init];
    return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeGeneral];
}

- (void)selectRoute:(NSString*)route notifyDelegate:(BOOL)notify {
    NSIndexPath* path = [self indexPathForRoute:route];
    if (path == nil) return;
    self.selectedRoute = route;
    [self.collectionView selectItemAtIndexPath:path
                                      animated:NO
                                scrollPosition:UICollectionViewScrollPositionNone];
    if (notify && self.delegate != nil) {
        [self.delegate settingsSidebar:self didSelectItem:[self itemAtIndexPath:path]];
    }
}

- (void)applySearchText:(NSString*)searchText {
    self.activeSearchText = searchText ?: @"";
    NSString* needle = [searchText
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (needle.length == 0) {
        self.visibleSections = self.allSections;
    } else {
        NSMutableArray* filteredSections = [NSMutableArray array];
        for (NSArray<NSDictionary*>* section in self.allSections) {
            NSPredicate* predicate = [NSPredicate predicateWithBlock:
                ^BOOL(NSDictionary* item, NSDictionary<NSString*, id>* bindings) {
                    (void)bindings;
                    return [item[@"title"] rangeOfString:needle options:NSCaseInsensitiveSearch].location != NSNotFound ||
                           [item[@"summary"] rangeOfString:needle options:NSCaseInsensitiveSearch].location != NSNotFound;
                }];
            NSArray* filtered = [section filteredArrayUsingPredicate:predicate];
            if (filtered.count > 0) [filteredSections addObject:filtered];
        }
        self.visibleSections = filteredSections;
    }
    [self.collectionView reloadData];
    self.emptySearchLabel.hidden = self.visibleSections.count > 0;
    if (self.selectedRoute.length > 0) {
        NSIndexPath* selected = [self indexPathForRoute:self.selectedRoute];
        if (selected != nil) {
            [self.collectionView selectItemAtIndexPath:selected
                                              animated:NO
                                        scrollPosition:UICollectionViewScrollPositionNone];
        }
    }
}

- (void)collectionView:(UICollectionView*)collectionView
    didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    NSDictionary* item = [self itemAtIndexPath:indexPath];
    NSString* route = item[@"route"];
    if (route.length == 0) return;
    self.selectedRoute = route;

    if (self.delegate != nil) {
        [self.delegate settingsSidebar:self didSelectItem:item];
        return;
    }

    UIViewController* detail = self.stackDetails[route];
    if (detail == nil) {
        detail = [self makeControllerForRoute:route];
        self.stackDetails[route] = detail;
    }
    [self.navigationController pushViewController:detail animated:YES];
}

@end

@interface MosaicSettingsWindowController () <MosaicSettingsSidebarDelegate, UINavigationControllerDelegate>
@property(nonatomic, strong) MosaicSettingsSidebarController* sidebar;
@property(nonatomic, strong) UISearchTextField* searchField;
@property(nonatomic, strong) UINavigationController* detailNavigation;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* cachedDetails;
@property(nonatomic, strong) NSMutableArray<NSString*>* historyRoutes;
@property(nonatomic, assign) NSInteger historyIndex;
@property(nonatomic, strong) UIView* mutableTitleBarAccessoryView;
@property(nonatomic, strong) UIButton* historyBackButton;
@property(nonatomic, strong) UIButton* historyForwardButton;
@property(nonatomic, strong) UILabel* historyContextLabel;
@property(nonatomic, strong) UIStackView* nestedActionStack;
@end

@implementation MosaicSettingsWindowController

- (instancetype)init {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _cachedDetails = [NSMutableDictionary dictionary];
        _historyRoutes = [NSMutableArray array];
        _historyIndex = -1;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = MOSAICSettingsDetailBackground();
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(settingsIconStyleChanged:)
                                               name:MOSAICSettingsIconStyleDidChangeNotification
                                             object:nil];

    UIView* sidebarSurface = [[UIView alloc] initWithFrame:CGRectZero];
    sidebarSurface.translatesAutoresizingMaskIntoConstraints = NO;
    sidebarSurface.backgroundColor = MOSAICSettingsSidebarBackground();
    sidebarSurface.mosaicVisualRole = MosaicVisualRoleSettingsSidebar;
    [self.view addSubview:sidebarSurface];

    UIView* divider = [[UIView alloc] initWithFrame:CGRectZero];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    divider.backgroundColor = [UIColor.separatorColor colorWithAlphaComponent:0.50];
    divider.mosaicVisualRole = MosaicVisualRoleTechnicalRule;
    [self.view addSubview:divider];

    UIView* detailSurface = [[UIView alloc] initWithFrame:CGRectZero];
    detailSurface.translatesAutoresizingMaskIntoConstraints = NO;
    detailSurface.backgroundColor = MOSAICSettingsDetailBackground();
    detailSurface.mosaicVisualRole = MosaicVisualRoleSettingsDetail;
    [self.view addSubview:detailSurface];

    self.searchField = [[UISearchTextField alloc] initWithFrame:CGRectZero];
    self.searchField.translatesAutoresizingMaskIntoConstraints = NO;
    self.searchField.mosaicVisualRole = MosaicVisualRoleSettingsSearchField;
    self.searchField.placeholder = MOSAICL(@"common.search");
    self.searchField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.searchField.autocorrectionType = UITextAutocorrectionTypeNo;
    self.searchField.backgroundColor = UIColor.tertiarySystemFillColor;
    self.searchField.font = MOSAICAppleFontBody();
    self.searchField.textColor = UIColor.labelColor;
    self.searchField.leftView.tintColor = UIColor.secondaryLabelColor;
    self.searchField.clearButtonMode = UITextFieldViewModeWhileEditing;
    MOSAICAppleApplyContinuousCorner(self.searchField.layer, MOSAICAppleRadiusCompact());
    self.searchField.layer.borderWidth = 0.5;
    self.searchField.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.28].CGColor;
    self.searchField.clipsToBounds = YES;
    [self.searchField addTarget:self action:@selector(searchFieldChanged:)
               forControlEvents:UIControlEventEditingChanged];
    [sidebarSurface addSubview:self.searchField];

    self.sidebar = [[MosaicSettingsSidebarController alloc] init];
    self.sidebar.delegate = self;
    [self addChildViewController:self.sidebar];
    self.sidebar.view.translatesAutoresizingMaskIntoConstraints = NO;
    [sidebarSurface addSubview:self.sidebar.view];
    [self.sidebar didMoveToParentViewController:self];

    UIViewController* placeholder = [[UIViewController alloc] init];
    placeholder.view.backgroundColor = MOSAICSettingsDetailBackground();
    self.detailNavigation = [[UINavigationController alloc] initWithRootViewController:placeholder];
    self.detailNavigation.delegate = self;
    self.detailNavigation.navigationBar.prefersLargeTitles = NO;
    UINavigationBarAppearance* appearance = [[UINavigationBarAppearance alloc] init];
    [appearance configureWithOpaqueBackground];
    appearance.backgroundColor = MOSAICSettingsDetailBackground();
    appearance.shadowColor = UIColor.clearColor;
    appearance.titleTextAttributes = @{
        NSForegroundColorAttributeName : UIColor.labelColor,
        NSFontAttributeName : [UIFont systemFontOfSize:14.0 weight:UIFontWeightSemibold],
    };
    self.detailNavigation.navigationBar.standardAppearance = appearance;
    self.detailNavigation.navigationBar.scrollEdgeAppearance = appearance;
    self.detailNavigation.navigationBar.compactAppearance = appearance;
    [self.detailNavigation setNavigationBarHidden:YES animated:NO];
    [self addChildViewController:self.detailNavigation];
    self.detailNavigation.view.translatesAutoresizingMaskIntoConstraints = NO;
    [detailSurface addSubview:self.detailNavigation.view];
    [self.detailNavigation didMoveToParentViewController:self];

    [NSLayoutConstraint activateConstraints:@[
        [sidebarSurface.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [sidebarSurface.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [sidebarSurface.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [sidebarSurface.widthAnchor constraintEqualToConstant:320.0],
        [divider.leadingAnchor constraintEqualToAnchor:sidebarSurface.trailingAnchor],
        [divider.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [divider.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [divider.widthAnchor constraintEqualToConstant:(1.0 / UIScreen.mainScreen.scale)],
        [detailSurface.leadingAnchor constraintEqualToAnchor:divider.trailingAnchor],
        [detailSurface.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [detailSurface.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [detailSurface.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.searchField.topAnchor constraintEqualToAnchor:sidebarSurface.topAnchor constant:8.0],
        [self.searchField.leadingAnchor constraintEqualToAnchor:sidebarSurface.leadingAnchor constant:12.0],
        [self.searchField.trailingAnchor constraintEqualToAnchor:sidebarSurface.trailingAnchor constant:-12.0],
        [self.searchField.heightAnchor constraintEqualToConstant:32.0],
        [self.sidebar.view.leadingAnchor constraintEqualToAnchor:sidebarSurface.leadingAnchor],
        [self.sidebar.view.trailingAnchor constraintEqualToAnchor:sidebarSurface.trailingAnchor],
        [self.sidebar.view.topAnchor constraintEqualToAnchor:self.searchField.bottomAnchor constant:6.0],
        [self.sidebar.view.bottomAnchor constraintEqualToAnchor:sidebarSurface.bottomAnchor],
        [self.detailNavigation.view.leadingAnchor constraintEqualToAnchor:detailSurface.leadingAnchor],
        [self.detailNavigation.view.trailingAnchor constraintEqualToAnchor:detailSurface.trailingAnchor],
        [self.detailNavigation.view.topAnchor constraintEqualToAnchor:detailSurface.topAnchor],
        [self.detailNavigation.view.bottomAnchor constraintEqualToAnchor:detailSurface.bottomAnchor],
    ]];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)settingsIconStyleChanged:(NSNotification*)notification {
    (void)notification;
    [self.sidebar.collectionView reloadData];
    NSString* route = self.sidebar.selectedRoute;
    if (route.length == 0) return;
    NSDictionary* item = [self.sidebar itemForRoute:route];
    if (item == nil) return;
    [self.cachedDetails removeAllObjects];
    dispatch_async(dispatch_get_main_queue(), ^{
        [self displayItem:item recordHistory:NO];
    });
}

- (void)navigationController:(UINavigationController*)navigationController
     willShowViewController:(UIViewController*)viewController
                   animated:(BOOL)animated {
    (void)animated;
    [navigationController setNavigationBarHidden:YES animated:NO];
    BOOL nested = navigationController.viewControllers.count > 1;
    self.historyContextLabel.text = nested ? (viewController.title ?: @"") : @"";
    self.historyContextLabel.hidden = !nested || self.historyContextLabel.text.length == 0;
    [self updateNestedActionsForViewController:viewController];
    [self updateHistoryButtons];
}

- (void)searchFieldChanged:(UISearchTextField*)searchField {
    [self.sidebar applySearchText:searchField.text ?: @""];
}

- (UIView*)titleBarAccessoryView {
    if (self.mutableTitleBarAccessoryView != nil) return self.mutableTitleBarAccessoryView;

    UIView* cluster = [[UIView alloc] initWithFrame:CGRectZero];
    cluster.translatesAutoresizingMaskIntoConstraints = NO;
    cluster.backgroundColor = UIColor.clearColor;

    self.historyBackButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.historyForwardButton = [UIButton buttonWithType:UIButtonTypeSystem];
    for (UIButton* button in @[ self.historyBackButton, self.historyForwardButton ]) {
        button.translatesAutoresizingMaskIntoConstraints = NO;
        button.tintColor = UIColor.secondaryLabelColor;
        [cluster addSubview:button];
    }
    UIImageSymbolConfiguration* historySymbolConfiguration =
        [UIImageSymbolConfiguration configurationWithPointSize:12.0 weight:UIImageSymbolWeightMedium];
    UIButtonConfiguration* historyButtonConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    historyButtonConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 5.0, 4.0, 5.0);
    self.historyBackButton.configuration = historyButtonConfiguration;
    self.historyForwardButton.configuration = historyButtonConfiguration;
    [self.historyBackButton setImage:[[UIImage systemImageNamed:@"chevron.left"]
        imageByApplyingSymbolConfiguration:historySymbolConfiguration] forState:UIControlStateNormal];
    [self.historyForwardButton setImage:[[UIImage systemImageNamed:@"chevron.right"]
        imageByApplyingSymbolConfiguration:historySymbolConfiguration] forState:UIControlStateNormal];
    self.historyBackButton.accessibilityLabel = MOSAICL(@"common.back");
    self.historyForwardButton.accessibilityLabel = MOSAICL(@"settings.window.forward");
    [self.historyBackButton addTarget:self action:@selector(historyBack)
                     forControlEvents:UIControlEventPrimaryActionTriggered];
    [self.historyForwardButton addTarget:self action:@selector(historyForward)
                        forControlEvents:UIControlEventPrimaryActionTriggered];

    [NSLayoutConstraint activateConstraints:@[
        [cluster.widthAnchor constraintEqualToConstant:62.0],
        [cluster.heightAnchor constraintEqualToConstant:30.0],
        [self.historyBackButton.leadingAnchor constraintEqualToAnchor:cluster.leadingAnchor],
        [self.historyBackButton.topAnchor constraintEqualToAnchor:cluster.topAnchor],
        [self.historyBackButton.bottomAnchor constraintEqualToAnchor:cluster.bottomAnchor],
        [self.historyBackButton.widthAnchor constraintEqualToConstant:29.0],
        [self.historyForwardButton.leadingAnchor constraintEqualToAnchor:self.historyBackButton.trailingAnchor constant:4.0],
        [self.historyForwardButton.trailingAnchor constraintEqualToAnchor:cluster.trailingAnchor],
        [self.historyForwardButton.topAnchor constraintEqualToAnchor:cluster.topAnchor],
        [self.historyForwardButton.bottomAnchor constraintEqualToAnchor:cluster.bottomAnchor],
        [self.historyForwardButton.widthAnchor constraintEqualToConstant:29.0],
    ]];

    self.historyContextLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.historyContextLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold];
    self.historyContextLabel.textColor = UIColor.secondaryLabelColor;
    self.historyContextLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.historyContextLabel.hidden = YES;
    [self.historyContextLabel.widthAnchor constraintLessThanOrEqualToConstant:260.0].active = YES;

    self.nestedActionStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.nestedActionStack.axis = UILayoutConstraintAxisHorizontal;
    self.nestedActionStack.alignment = UIStackViewAlignmentCenter;
    self.nestedActionStack.spacing = 4.0;
    self.nestedActionStack.hidden = YES;

    UIStackView* accessory = [[UIStackView alloc]
        initWithArrangedSubviews:@[ cluster, self.historyContextLabel, self.nestedActionStack ]];
    accessory.translatesAutoresizingMaskIntoConstraints = NO;
    accessory.axis = UILayoutConstraintAxisHorizontal;
    accessory.alignment = UIStackViewAlignmentCenter;
    accessory.spacing = 10.0;
    self.mutableTitleBarAccessoryView = accessory;
    [self updateHistoryButtons];
    return accessory;
}

- (void)updateNestedActionsForViewController:(UIViewController*)viewController {
    if (self.nestedActionStack == nil) return;
    for (UIView* view in [self.nestedActionStack.arrangedSubviews copy]) {
        [self.nestedActionStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    BOOL nested = self.detailNavigation.viewControllers.count > 1;
    NSArray<UIBarButtonItem*>* items = nested ? viewController.navigationItem.rightBarButtonItems : @[];
    NSMutableArray<UIBarButtonItem*>* visibleItems = [NSMutableArray array];
    for (UIBarButtonItem* item in items) {
        NSString* actionName = item.action != NULL ? NSStringFromSelector(item.action).lowercaseString : @"";
        // Root settings controllers still carry legacy modal close buttons.
        // A nested macOS-style page already has Back in the title bar, so do
        // not mirror dismiss/close affordances into the desktop chrome.
        if ([actionName containsString:@"close"] || [actionName containsString:@"dismiss"]) continue;
        [visibleItems addObject:item];
        if (visibleItems.count == 3) break;
    }
    NSUInteger count = visibleItems.count;
    for (NSUInteger index = 0; index < count; ++index) {
        UIBarButtonItem* item = visibleItems[index];
        NSString* label = item.accessibilityLabel ?: item.title ?: @"Action";
        UIImage* image = item.image;
        if (image == nil) {
            NSString* lower = label.lowercaseString;
            if ([lower containsString:@"share"]) image = [UIImage systemImageNamed:@"square.and.arrow.up"];
            else if ([lower containsString:@"canc"] || [lower containsString:@"delete"]) image = [UIImage systemImageNamed:@"trash"];
            else image = [UIImage systemImageNamed:@"ellipsis"];
        }
        UIAction* action = [UIAction actionWithHandler:^(__kindof UIAction* sender) {
            (void)sender;
            if (item.action != NULL) {
                [UIApplication.sharedApplication sendAction:item.action to:item.target from:item forEvent:nil];
            }
        }];
        UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem primaryAction:item.menu == nil ? action : nil];
        UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
        configuration.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 5.0, 4.0, 5.0);
        configuration.preferredSymbolConfigurationForImage =
            [UIImageSymbolConfiguration configurationWithPointSize:14.0 weight:UIImageSymbolWeightRegular];
        button.configuration = configuration;
        if (item.menu != nil) {
            button.menu = item.menu;
            button.showsMenuAsPrimaryAction = YES;
        }
        button.translatesAutoresizingMaskIntoConstraints = NO;
        button.tintColor = UIColor.secondaryLabelColor;
        [button setImage:image forState:UIControlStateNormal];
        button.accessibilityLabel = label;
        button.backgroundColor = UIColor.clearColor;
        [NSLayoutConstraint activateConstraints:@[
            [button.widthAnchor constraintEqualToConstant:30.0],
            [button.heightAnchor constraintEqualToConstant:30.0],
        ]];
        [self.nestedActionStack addArrangedSubview:button];
    }
    self.nestedActionStack.hidden = count == 0;
}

- (void)updateHistoryButtons {
    BOOL nested = self.detailNavigation.viewControllers.count > 1;
    self.historyBackButton.enabled = nested || self.historyIndex > 0;
    self.historyForwardButton.enabled = !nested && self.historyIndex >= 0 &&
        self.historyIndex + 1 < (NSInteger)self.historyRoutes.count;
}

- (void)displayItem:(NSDictionary*)item recordHistory:(BOOL)recordHistory {
    NSString* route = item[@"route"];
    if (route.length == 0) return;
    if (recordHistory) {
        NSString* current = self.historyIndex >= 0 && self.historyIndex < (NSInteger)self.historyRoutes.count
            ? self.historyRoutes[(NSUInteger)self.historyIndex] : nil;
        if (![current isEqualToString:route]) {
            NSRange forwardRange = NSMakeRange((NSUInteger)(self.historyIndex + 1),
                self.historyRoutes.count - (NSUInteger)(self.historyIndex + 1));
            if (forwardRange.length > 0) [self.historyRoutes removeObjectsInRange:forwardRange];
            [self.historyRoutes addObject:route];
            self.historyIndex = (NSInteger)self.historyRoutes.count - 1;
        }
    }

    UIViewController* detail = self.cachedDetails[route];
    if (detail == nil) {
        UIViewController* content = [self.sidebar makeControllerForRoute:route];
        detail = [[MosaicSettingsDetailContainerController alloc]
            initWithContentController:content item:item];
        self.cachedDetails[route] = detail;
    }
    [self updateHistoryButtons];
    [self.detailNavigation setViewControllers:@[ detail ] animated:NO];
    [self updateNestedActionsForViewController:detail];
}

- (void)navigateHistoryByOffset:(NSInteger)offset {
    NSInteger target = self.historyIndex + offset;
    if (target < 0 || target >= (NSInteger)self.historyRoutes.count) return;
    self.historyIndex = target;
    [self updateHistoryButtons];
    NSString* route = self.historyRoutes[(NSUInteger)target];
    NSDictionary* item = [self.sidebar itemForRoute:route];
    if (item == nil) return;
    [self.sidebar selectRoute:route notifyDelegate:NO];
    [self displayItem:item recordHistory:NO];
}

- (void)historyBack {
    if (self.detailNavigation.viewControllers.count > 1) {
        [self.detailNavigation popViewControllerAnimated:YES];
        return;
    }
    [self navigateHistoryByOffset:-1];
}

- (void)historyForward {
    if (self.detailNavigation.viewControllers.count > 1) return;
    [self navigateHistoryByOffset:1];
}

- (void)settingsSidebar:(MosaicSettingsSidebarController*)sidebar
         didSelectItem:(NSDictionary*)item {
    (void)sidebar;
    [self displayItem:item recordHistory:YES];
}

@end

NS_ASSUME_NONNULL_END
