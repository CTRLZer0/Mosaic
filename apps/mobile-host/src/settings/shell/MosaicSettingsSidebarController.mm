/*
 * Mosaic — settings sidebar routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: cached, category-local settings navigation.
 * Changelog:
 * - 2026-08-31: restore the Credits category in the settings sidebar.
 * - 2026-08-30: expose configurable per-app performance HUD settings.
 * - 2026-08-30: add dedicated Device Lab routing.
 * - 2026-08-29: preserve diagnostics and add updateable runtime/toolchain routing.
 * - 2026-08-29: add Mosaic host diagnostics and hang-report routing.
 * - 2026-08-29: route Library to the dedicated per-app maintenance browser.
 * - 2026-08-29: keep category navigation in the primary column of expanded split settings.
 * - 2026-08-29: expose the phone Home editor only on iPhone.
 * - 2026-08-29: push details on compact phone navigation instead of requiring a split view.
 * - 2026-08-28: route logs through a dedicated lightweight overview.
 * - 2026-08-28: route heavy categories to dedicated responsive controllers.
 */
#import "MosaicSettingsSidebarController.h"

#import "MosaicAccountController.h"
#import "MosaicAppearanceSettingsController.h"
#import "MosaicDeviceLabSettingsController.h"
#import "MosaicDiagnosticsController.h"
#import "MosaicLibrarySettingsController.h"
#import "MosaicLogOverviewController.h"
#import "MosaicPerformanceSettingsController.h"
#import "MosaicPhoneHomeEditorController.h"
#import "MosaicResponsiveSettingsController.h"
#import "MosaicRuntimeSettingsController.h"
#import "MosaicSettingsController.h"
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

@interface MosaicSettingsSidebarController ()
@property(nonatomic, strong) NSArray<NSDictionary*>* categories;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* cachedDetails;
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
    self = [super initWithCollectionViewLayout:layout];
    if (self) {
        _cachedDetails = [NSMutableDictionary dictionary];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Impostazioni";
    [self.collectionView registerClass:UICollectionViewListCell.class
            forCellWithReuseIdentifier:@"SidebarCell"];
    self.collectionView.backgroundColor = UIColor.clearColor;

    NSMutableArray<NSDictionary*>* categories = [@[
        @{ @"title" : @"Generale", @"icon" : @"gearshape", @"route" : kRouteGeneral },
        @{ @"title" : @"Account", @"icon" : @"person.crop.circle", @"route" : kRouteAccount },
        @{ @"title" : @"Aspetto", @"icon" : @"paintbrush", @"route" : kRouteAppearance },
    ] mutableCopy];
    if (UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPhone) {
        [categories addObject:@{ @"title" : @"Home iPhone", @"icon" : @"apps.iphone", @"route" : kRoutePhoneHome }];
    }
    [categories addObjectsFromArray:@[
        @{ @"title" : @"Libreria", @"icon" : @"square.grid.2x2", @"route" : kRouteLibrary },
        @{ @"title" : @"Esecuzione", @"icon" : @"cpu", @"route" : kRouteExecution },
        @{ @"title" : @"Runtime", @"icon" : @"shippingbox", @"route" : kRouteRuntime },
        @{ @"title" : @"Compatibilità", @"icon" : @"checkmark.shield", @"route" : kRouteCompatibility },
        @{ @"title" : @"Archiviazione", @"icon" : @"internaldrive", @"route" : kRouteStorage },
        @{ @"title" : @"Log", @"icon" : @"doc.text", @"route" : kRouteLogs },
        @{ @"title" : @"Diagnostica", @"icon" : @"stethoscope", @"route" : kRouteDiagnostics },
        @{ @"title" : @"Prestazioni", @"icon" : @"gauge.with.dots.needle.50percent", @"route" : kRoutePerformance },
        @{ @"title" : @"Device Lab", @"icon" : @"ipad.and.iphone", @"route" : kRouteDeviceLab },
        @{ @"title" : @"Sviluppatore", @"icon" : @"hammer", @"route" : kRouteDeveloper },
        @{ @"title" : @"Crediti", @"icon" : @"heart", @"route" : kRouteCredits },
    ]];
    self.categories = categories;
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];

    // The primary column of a UISplitViewController commonly receives a
    // compact horizontal size class even while the split itself is expanded.
    // Do not use the sidebar's trait collection to decide navigation mode: it
    // would push the selected page into the sidebar and duplicate the detail.
    if (![self usesStackNavigation] &&
        self.collectionView.indexPathsForSelectedItems.count == 0 &&
        self.categories.count > 0) {
        [self.collectionView selectItemAtIndexPath:[NSIndexPath indexPathForItem:0 inSection:0]
                                          animated:NO
                                    scrollPosition:UICollectionViewScrollPositionNone];
    }
}

- (BOOL)usesStackNavigation {
    UISplitViewController* split = self.splitViewController;
    return split == nil || split.isCollapsed;
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    return 1;
}

- (NSInteger)collectionView:(UICollectionView*)collectionView
     numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    (void)section;
    return (NSInteger)self.categories.count;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    UICollectionViewListCell* cell = (UICollectionViewListCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:@"SidebarCell" forIndexPath:indexPath];
    NSDictionary* item = self.categories[indexPath.item];
    UIListContentConfiguration* content =
        [UIListContentConfiguration sidebarCellConfiguration];
    content.text = item[@"title"];
    content.textProperties.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    content.image = [UIImage systemImageNamed:item[@"icon"]];
    content.imageProperties.tintColor = UIColor.secondaryLabelColor;
    content.imageProperties.reservedLayoutSize = CGSizeMake(24, 24);
    cell.contentConfiguration = content;
    cell.accessories = [self usesStackNavigation]
        ? @[ [[UICellAccessoryDisclosureIndicator alloc] init] ] : @[];
    return cell;
}

- (UIViewController*)makeControllerForRoute:(NSString*)route {
    if ([route isEqualToString:kRouteAccount]) return [[MosaicAccountController alloc] init];
    if ([route isEqualToString:kRouteAppearance]) return [[MosaicAppearanceSettingsController alloc] init];
    if ([route isEqualToString:kRoutePhoneHome]) return [[MosaicPhoneHomeEditorController alloc] init];
    if ([route isEqualToString:kRouteLibrary]) {
        return [[MosaicLibrarySettingsController alloc] init];
    }
    if ([route isEqualToString:kRouteRuntime]) {
        return [[MosaicRuntimeSettingsController alloc] init];
    }
    if ([route isEqualToString:kRouteStorage]) {
        return [[MosaicStorageSettingsController alloc] initWithMode:MOSAICStorageSettingsModeStorage];
    }
    if ([route isEqualToString:kRouteExecution]) {
        return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeExecution];
    }
    if ([route isEqualToString:kRouteCompatibility]) {
        return [[MosaicResponsiveSettingsController alloc] initWithMode:MOSAICResponsiveSettingsModeCompatibility];
    }
    if ([route isEqualToString:kRoutePerformance]) {
        return [[MosaicPerformanceSettingsController alloc] init];
    }
    if ([route isEqualToString:kRouteDeviceLab]) {
        return [[MosaicDeviceLabSettingsController alloc] init];
    }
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

- (void)collectionView:(UICollectionView*)collectionView
    didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    NSString* route = self.categories[indexPath.item][@"route"];
    UIViewController* detail = self.cachedDetails[route];
    if (detail == nil) {
        detail = [self makeControllerForRoute:route];
        self.cachedDetails[route] = detail;
    }

    UISplitViewController* split = self.splitViewController;
    // A compact trait does not necessarily mean that the split is collapsed
    // (Stage Manager and external displays can report compact traits while
    // still showing two columns). Pushing into the primary navigation stack
    // in that state duplicates the detail page in both columns and leaves the
    // sidebar apparently stuck on “Generale”. Use the split's actual collapsed
    // state instead of the trait class.
    BOOL hasVisibleSecondary = split != nil && !split.isCollapsed &&
        [split viewControllerForColumn:UISplitViewControllerColumnSecondary] != nil;
    if (!hasVisibleSecondary) {
        if (detail.navigationController == self.navigationController &&
            [self.navigationController.viewControllers containsObject:detail]) {
            [self.navigationController popToViewController:detail animated:YES];
        } else {
            [self.navigationController pushViewController:detail animated:YES];
        }
        return;
    }

    UINavigationController* navigation =
        (UINavigationController*)[split viewControllerForColumn:UISplitViewControllerColumnSecondary];
    if ([navigation isKindOfClass:UINavigationController.class]) {
        // Keep one stable secondary navigation controller. Replacing its
        // stack avoids UIKit's adaptive append behavior and guarantees that a
        // newly selected category fills the entire detail column.
        [navigation setViewControllers:@[ detail ] animated:NO];
        [split showColumn:UISplitViewControllerColumnSecondary];
    } else {
        UINavigationController* replacement = [[UINavigationController alloc]
            initWithRootViewController:detail];
        [split setViewController:replacement forColumn:UISplitViewControllerColumnSecondary];
        [split showColumn:UISplitViewControllerColumnSecondary];
    }
}

@end

NS_ASSUME_NONNULL_END
