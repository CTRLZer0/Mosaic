/*
 * Mosaic — application library picker integration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: library presentation, document-type routing and Store navigation.
 * Changelog: 2026-08-27 — broaden document-provider imports and report import progress.
 */

#import "MosaicGridController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicAppDetailSheet.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicLogManager.h"
#import "MosaicRuntime.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsSidebarController.h"
#import "MosaicStoreController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kSortModeKey = @"MOSAICSortMode";
static NSString* const kTapActionKey = @"MOSAICTapAction";
static NSString* const kDragReorderKey = @"MOSAICDragReorder";
static NSString* const kLongPressMenuKey = @"MOSAICLongPressMenu";
static NSString* const kEditScreenRequestNotification = @"MOSAICEditScreenRequest";

/// Reads a BOOL setting that defaults to YES when never set.
static BOOL MOSAICBoolSetting(NSString* key, BOOL defaultValue) {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    return [defaults objectForKey:key] ? [defaults boolForKey:key] : defaultValue;
}

/// What a single tap on an app icon does. Configurable from Settings.
typedef NS_ENUM(NSInteger, MOSAICTapAction) {
    MOSAICTapActionLaunch = 0,  // default: open immediately
    MOSAICTapActionDetails = 1, // show the info sheet instead
};

typedef NS_ENUM(NSInteger, MOSAICCompatibilityFilter) {
    MOSAICCompatibilityFilterAll = 0,
    MOSAICCompatibilityFilterReady,
    MOSAICCompatibilityFilterPreparationRequired,
    MOSAICCompatibilityFilterExperimental,
    MOSAICCompatibilityFilterUnsupported,
};

#pragma mark - Grid cell

@interface MosaicGridCell : UICollectionViewCell
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UIButton* deleteBadge;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* entry;
@property(nonatomic, assign) BOOL jiggling;
@end

@interface MosaicSectionHeaderView : UICollectionReusableView
@property(nonatomic, strong) UIView* separatorView;
@property(nonatomic, strong) UILabel* titleLabel;
@end

@implementation MosaicSectionHeaderView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) {
        return nil;
    }
    self.separatorView = [[UIView alloc] initWithFrame:CGRectZero];
    self.separatorView.translatesAutoresizingMaskIntoConstraints = NO;
    self.separatorView.backgroundColor = UIColor.separatorColor;
    [self addSubview:self.separatorView];
    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.titleLabel.textColor = UIColor.secondaryLabelColor;
    self.titleLabel.adjustsFontForContentSizeCategory = YES;
    [self addSubview:self.titleLabel];
    [NSLayoutConstraint activateConstraints:@[
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:3],
        [self.titleLabel.heightAnchor constraintEqualToConstant:22],
        [self.separatorView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.separatorView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.separatorView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-3],
        [self.separatorView.heightAnchor constraintEqualToConstant:1.0],
    ]];
    return self;
}

@end

@implementation MosaicGridCell

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) {
        return nil;
    }
    self.backgroundColor = UIColor.clearColor;

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.layer.cornerRadius = 22;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconView.clipsToBounds = YES;
    self.iconView.backgroundColor = UIColor.secondarySystemBackgroundColor;
    [self.contentView addSubview:self.iconView];

    self.nameLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption2];
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.textAlignment = NSTextAlignmentCenter;
    self.nameLabel.numberOfLines = 2;
    self.nameLabel.textColor = UIColor.labelColor;
    [self.contentView addSubview:self.nameLabel];

    self.deleteBadge = [UIButton buttonWithType:UIButtonTypeSystem];
    self.deleteBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.deleteBadge.hidden = YES;
    [self.deleteBadge setImage:[UIImage systemImageNamed:@"minus.circle.fill"]
                      forState:UIControlStateNormal];
    self.deleteBadge.tintColor = UIColor.systemRedColor;
    [self.contentView addSubview:self.deleteBadge];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconView.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:6],
        [self.iconView.centerXAnchor constraintEqualToAnchor:self.contentView.centerXAnchor],
        [self.iconView.widthAnchor constraintEqualToConstant:76],
        [self.iconView.heightAnchor constraintEqualToConstant:76],

        [self.nameLabel.topAnchor constraintEqualToAnchor:self.iconView.bottomAnchor constant:6],
        [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:4],
        [self.nameLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-4],
        [self.deleteBadge.topAnchor constraintEqualToAnchor:self.iconView.topAnchor constant:-6],
        [self.deleteBadge.leadingAnchor constraintEqualToAnchor:self.iconView.leadingAnchor constant:-6],
        [self.deleteBadge.widthAnchor constraintEqualToConstant:26],
        [self.deleteBadge.heightAnchor constraintEqualToConstant:26],
    ]];
    return self;
}

- (void)setJiggling:(BOOL)jiggling {
    if (_jiggling == jiggling) {
        return;
    }
    _jiggling = jiggling;
    self.deleteBadge.hidden = !jiggling;
    if (jiggling) {
        [self startWobble];
    } else {
        [self stopWobble];
    }
}

- (void)startWobble {
    CAKeyframeAnimation* wobble = [CAKeyframeAnimation animationWithKeyPath:@"transform.rotation.z"];
    wobble.values = @[ @(-0.035), @(0.035), @(-0.035) ];
    wobble.duration = 0.22;
    wobble.repeatCount = HUGE_VALF;
    [self.iconView.layer addAnimation:wobble forKey:@"mosaic.wobble"];
}

- (void)stopWobble {
    [self.iconView.layer removeAnimationForKey:@"mosaic.wobble"];
}

- (void)prepareForReuse {
    [super prepareForReuse];
    self.jiggling = NO;
    [self stopWobble];
    self.entry = nil;
}

@end

#pragma mark - Home controller

@interface MosaicGridController () <
    UICollectionViewDataSource,
    UICollectionViewDelegate,
    UICollectionViewDragDelegate,
    UICollectionViewDropDelegate,
    UISearchResultsUpdating,
    UIDocumentPickerDelegate,
    MosaicAppDetailSheetDelegate>

@property(nonatomic, strong) UICollectionView* collectionView;
@property(nonatomic, strong) NSMutableArray<MOSAICLibraryEntry*>* entries;
@property(nonatomic, strong) NSArray<NSDictionary*>* librarySections;
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, assign) MOSAICSortMode sortMode;
@property(nonatomic, assign) MOSAICCompatibilityFilter compatibilityFilter;
@property(nonatomic, assign) BOOL jiggleMode;
@property(nonatomic, assign) BOOL executing;
@property(nonatomic, assign) BOOL launchPreparationInFlight;
@property(nonatomic, strong) MOSAICLibraryEntry* pendingLaunchEntry;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* draggingEntry;
@property(nonatomic, strong, nullable) NSIndexPath* lastDropDestination;
@property(nonatomic, strong, nullable) UIView* importProgressOverlay;
@property(nonatomic, strong, nullable) UIProgressView* importProgressView;
@property(nonatomic, strong, nullable) UILabel* importProgressLabel;
@property(nonatomic, strong, nullable) UILabel* importProgressStatusLabel;
@end

@implementation MosaicGridController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = @"Mosaic";

    self.entries = [NSMutableArray array];
    self.librarySections = @[];
    self.sortMode = (MOSAICSortMode)[NSUserDefaults.standardUserDefaults
        integerForKey:kSortModeKey];

    [self buildSearchController];
    [self buildCollectionView];
    [self buildNavigationItems];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(editScreenRequested)
                                               name:kEditScreenRequestNotification
                                             object:nil];

    [self applySortAndReload];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    if (!self.executing) {
        [self applySortAndReload];
    }
}

#pragma mark - Setup

- (void)buildSearchController {
    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.hidesNavigationBarDuringPresentation = NO;
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;
}

- (void)buildCollectionView {
    UICollectionViewCompositionalLayout* layout =
        [[UICollectionViewCompositionalLayout alloc] initWithSectionProvider:
            ^NSCollectionLayoutSection*(NSInteger section,
                                        id<NSCollectionLayoutEnvironment> environment) {
        (void)section;
        CGFloat width = environment.container.effectiveContentSize.width;
        NSInteger columnCount = [self columnCountForWidth:width];

        NSCollectionLayoutSize* itemSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension
                fractionalWidthDimension:1.0 / (CGFloat)columnCount]
                   heightDimension:[NSCollectionLayoutDimension fractionalHeightDimension:1.0]];
        NSCollectionLayoutItem* item =
            [NSCollectionLayoutItem itemWithLayoutSize:itemSize];

        NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:130]];
        NSCollectionLayoutGroup* group =
            [NSCollectionLayoutGroup horizontalGroupWithLayoutSize:groupSize
                                                  repeatingSubitem:item
                                                             count:columnCount];
        group.interItemSpacing = [NSCollectionLayoutSpacing fixedSpacing:16];

        NSCollectionLayoutSection* layoutSection =
            [NSCollectionLayoutSection sectionWithGroup:group];
        layoutSection.interGroupSpacing = 16;
        layoutSection.contentInsets = NSDirectionalEdgeInsetsMake(4, 24, 24, 24);
        NSCollectionLayoutSize* headerSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:36]];
        NSCollectionLayoutBoundarySupplementaryItem* header =
            [NSCollectionLayoutBoundarySupplementaryItem
                boundarySupplementaryItemWithLayoutSize:headerSize
                                            elementKind:UICollectionElementKindSectionHeader
                                              alignment:NSRectAlignmentTop];
        layoutSection.boundarySupplementaryItems = @[ header ];
        return layoutSection;
    }];

    self.collectionView =
        [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:layout];
    self.collectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionView.backgroundColor = UIColor.systemBackgroundColor;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.dragDelegate = self;
    self.collectionView.dropDelegate = self;
    self.collectionView.dragInteractionEnabled = YES;
    self.collectionView.alwaysBounceVertical = YES;
    [self.collectionView registerClass:MosaicGridCell.class
            forCellWithReuseIdentifier:@"MosaicGridCell"];
    [self.collectionView registerClass:MosaicSectionHeaderView.class
             forSupplementaryViewOfKind:UICollectionElementKindSectionHeader
                    withReuseIdentifier:@"MosaicSectionHeader"];
    [self.view addSubview:self.collectionView];

    [NSLayoutConstraint activateConstraints:@[
        [self.collectionView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.collectionView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.collectionView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.collectionView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (void)buildNavigationItems {
    UIBarButtonItem* addButton =
        [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemAdd
                                                      target:self
                                                      action:@selector(addApplicationTapped)];
    self.navigationItem.rightBarButtonItems = @[ addButton ];

    UIBarButtonItem* libraryMenuButton =
        [[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"arrow.up.arrow.down"]
                                         style:UIBarButtonItemStylePlain
                                        target:nil
                                        action:nil];
    libraryMenuButton.menu = [self libraryMenu];
    self.navigationItem.leftBarButtonItem = libraryMenuButton;

    UIBarButtonItem* storeButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"bag"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(openStore)];
    storeButton.accessibilityLabel = @"Mac App Store";

    UIBarButtonItem* settingsButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"gearshape"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(openSettings)];
    self.navigationItem.rightBarButtonItems = @[ addButton, storeButton, settingsButton ];
}

- (NSInteger)columnCountForWidth:(CGFloat)width {
    CGFloat usable = width - 48;  // section insets
    NSInteger columns = (NSInteger)floor(usable / 110.0);
    return MAX(3, MIN(columns, 8));
}

#pragma mark - Sorting & data

- (NSArray<MOSAICLibraryEntry*>*)sortedApps {
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    switch (self.sortMode) {
        case MOSAICSortModeName:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(
                MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                return [a.name localizedCaseInsensitiveCompare:b.name];
            }];
        case MOSAICSortModeImportDate:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(
                MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                return [b.importedAt compare:a.importedAt];
            }];
        case MOSAICSortModeLastLaunch:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(
                MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                if (!a.lastLaunchAt && !b.lastLaunchAt) {
                    return NSOrderedSame;
                }
                if (!a.lastLaunchAt) {
                    return NSOrderedDescending;
                }
                if (!b.lastLaunchAt) {
                    return NSOrderedAscending;
                }
                return [b.lastLaunchAt compare:a.lastLaunchAt];
            }];
        case MOSAICSortModeSize:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(
                MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                uint64_t sizeA = [MOSAICLibraryManager.sharedManager bundleSizeForEntry:a];
                uint64_t sizeB = [MOSAICLibraryManager.sharedManager bundleSizeForEntry:b];
                if (sizeA == sizeB) {
                    return NSOrderedSame;
                }
                return sizeA < sizeB ? NSOrderedDescending : NSOrderedAscending;
            }];
        case MOSAICSortModeCustom:
        default:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(
                MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                if (a.orderIndex == b.orderIndex) {
                    return [a.importedAt compare:b.importedAt];
                }
                return a.orderIndex < b.orderIndex ? NSOrderedAscending : NSOrderedDescending;
            }];
    }
}

- (UIMenu*)sortMenu {
    NSArray<NSNumber*>* modes = @[
        @(MOSAICSortModeCustom), @(MOSAICSortModeName),
        @(MOSAICSortModeImportDate), @(MOSAICSortModeLastLaunch), @(MOSAICSortModeSize),
    ];
    NSArray<NSString*>* titles = @[
        @"Ordine personalizzato", @"Nome", @"Data di import", @"Ultimo avvio", @"Dimensione",
    ];
    NSMutableArray<UIAction*>* actions = [NSMutableArray array];
    [modes enumerateObjectsUsingBlock:^(NSNumber* modeNumber, NSUInteger index, BOOL* stop) {
        (void)stop;
        MOSAICSortMode mode = (MOSAICSortMode)modeNumber.integerValue;
        UIAction* action = [UIAction actionWithTitle:titles[index]
                                               image:nil
                                          identifier:nil
                                             handler:^(UIAction* action) {
            (void)action;
            [self setSortMode:mode];
        }];
        if (mode == self.sortMode) {
            action.state = UIMenuElementStateOn;
        }
        [actions addObject:action];
    }];
    return [UIMenu menuWithTitle:@"Ordinamento" children:actions];
}

- (void)setSortMode:(MOSAICSortMode)mode {
    _sortMode = mode;
    [NSUserDefaults.standardUserDefaults setInteger:mode forKey:kSortModeKey];
    [self applySortAndReload];
    self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
}

- (NSString*)titleForCompatibilityState:(MOSAICCompatibilityState)state {
    switch (state) {
        case MOSAICCompatibilityStateReady: return @"APP AVVIABILI";
        case MOSAICCompatibilityStatePreparationRequired: return @"APP DA PREPARARE";
        case MOSAICCompatibilityStateExperimental: return @"APP SPERIMENTALI";
        case MOSAICCompatibilityStateUnsupported: return @"APP NON SUPPORTATE";
    }
}

- (MOSAICCompatibilityState)stateForFilter:(MOSAICCompatibilityFilter)filter {
    switch (filter) {
        case MOSAICCompatibilityFilterReady: return MOSAICCompatibilityStateReady;
        case MOSAICCompatibilityFilterPreparationRequired:
            return MOSAICCompatibilityStatePreparationRequired;
        case MOSAICCompatibilityFilterExperimental: return MOSAICCompatibilityStateExperimental;
        case MOSAICCompatibilityFilterUnsupported: return MOSAICCompatibilityStateUnsupported;
        case MOSAICCompatibilityFilterAll:
        default: return MOSAICCompatibilityStateReady;
    }
}

- (UIMenu*)filterMenu {
    NSArray<NSDictionary*>* definitions = @[
        @{ @"title" : @"Tutte", @"filter" : @(MOSAICCompatibilityFilterAll) },
        @{ @"title" : @"Pronte", @"filter" : @(MOSAICCompatibilityFilterReady) },
        @{ @"title" : @"Preparazione richiesta", @"filter" : @(MOSAICCompatibilityFilterPreparationRequired) },
        @{ @"title" : @"Sperimentali", @"filter" : @(MOSAICCompatibilityFilterExperimental) },
        @{ @"title" : @"Non supportate", @"filter" : @(MOSAICCompatibilityFilterUnsupported) },
    ];
    NSMutableArray<UIAction*>* actions = [NSMutableArray array];
    for (NSDictionary* definition in definitions) {
        MOSAICCompatibilityFilter filter = (MOSAICCompatibilityFilter)
            [definition[@"filter"] integerValue];
        UIAction* action = [UIAction actionWithTitle:definition[@"title"]
                                               image:nil
                                          identifier:nil
                                             handler:^(UIAction* selected) {
            (void)selected;
            self.compatibilityFilter = filter;
            [self applySortAndReload];
            self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
        }];
        action.state = filter == self.compatibilityFilter
            ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    return [UIMenu menuWithTitle:@"Compatibilità" children:actions];
}

- (UIMenu*)libraryMenu {
    return [UIMenu menuWithTitle:@"Libreria"
                         children:@[ [self sortMenu], [self filterMenu] ]];
}

- (nullable MOSAICLibraryEntry*)entryAtIndexPath:(NSIndexPath*)indexPath {
    if (self.jiggleMode) {
        if (indexPath.section != 0 || indexPath.item < 0 ||
            indexPath.item >= (NSInteger)self.entries.count) {
            return nil;
        }
        return self.entries[indexPath.item];
    }
    if (indexPath.section < 0 || indexPath.section >= (NSInteger)self.librarySections.count) {
        return nil;
    }
    NSArray<MOSAICLibraryEntry*>* sectionEntries = self.librarySections[indexPath.section][@"entries"];
    if (indexPath.item < 0 || indexPath.item >= (NSInteger)sectionEntries.count) {
        return nil;
    }
    return sectionEntries[indexPath.item];
}

- (void)applySortAndReload {
    NSArray<MOSAICLibraryEntry*>* sorted = [self sortedApps];
    NSString* query = self.searchController.searchBar.text;
    if (query.length > 0) {
        NSMutableArray* filtered = [NSMutableArray array];
        for (MOSAICLibraryEntry* entry in sorted) {
            if ([entry.name localizedCaseInsensitiveContainsString:query] ||
                [entry.bundleIdentifier localizedCaseInsensitiveContainsString:query]) {
                [filtered addObject:entry];
            }
        }
        sorted = filtered;
    }
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    NSMutableDictionary<NSNumber*, NSMutableArray<MOSAICLibraryEntry*>*>* grouped =
        [NSMutableDictionary dictionary];
    NSMutableArray<MOSAICLibraryEntry*>* visible = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in sorted) {
        MOSAICCompatibilityState state = [manager compatibilityStateForEntry:entry];
        if (self.compatibilityFilter != MOSAICCompatibilityFilterAll &&
            state != [self stateForFilter:self.compatibilityFilter]) {
            continue;
        }
        NSNumber* key = @(state);
        if (grouped[key] == nil) {
            grouped[key] = [NSMutableArray array];
        }
        [grouped[key] addObject:entry];
        [visible addObject:entry];
    }
    [self.entries removeAllObjects];
    [self.entries addObjectsFromArray:visible];
    NSMutableArray<NSDictionary*>* sections = [NSMutableArray array];
    for (NSNumber* stateNumber in @[
        @(MOSAICCompatibilityStateReady),
        @(MOSAICCompatibilityStatePreparationRequired),
        @(MOSAICCompatibilityStateExperimental),
        @(MOSAICCompatibilityStateUnsupported),
    ]) {
        NSArray<MOSAICLibraryEntry*>* sectionEntries = grouped[stateNumber];
        if (sectionEntries.count == 0) {
            continue;
        }
        MOSAICCompatibilityState state = (MOSAICCompatibilityState)stateNumber.integerValue;
        [sections addObject:@{
            @"title" : [self titleForCompatibilityState:state],
            @"state" : stateNumber,
            @"entries" : sectionEntries,
        }];
    }
    self.librarySections = sections;
    [self.collectionView reloadData];
    [self updateEmptyState];
}

- (void)updateEmptyState {
    if (self.entries.count > 0) {
        self.collectionView.backgroundView = nil;
        return;
    }
    UIContentUnavailableConfiguration* empty =
        [UIContentUnavailableConfiguration emptyConfiguration];
    empty.image = [UIImage systemImageNamed:@"square.stack.3d.up.slash"];
    empty.text = @"Nessuna app";
    empty.secondaryText =
        (self.searchController.searchBar.text.length > 0 ||
         self.compatibilityFilter != MOSAICCompatibilityFilterAll)
            ? @"Nessun risultato con i filtri attivi."
            : @"Importa un bundle .app, un archivio .zip o un'immagine .dmg con il pulsante +.";
    UIContentUnavailableView* view =
        [[UIContentUnavailableView alloc] initWithConfiguration:empty];
    self.collectionView.backgroundView = view;
}

#pragma mark - Collection view data source

- (NSInteger)collectionView:(UICollectionView*)collectionView
     numberOfItemsInSection:(NSInteger)section {
    if (self.jiggleMode) {
        return section == 0 ? (NSInteger)self.entries.count : 0;
    }
    if (section < 0 || section >= (NSInteger)self.librarySections.count) {
        return 0;
    }
    return (NSInteger)[self.librarySections[section][@"entries"] count];
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    if (self.jiggleMode) {
        return self.entries.count > 0 ? 1 : 0;
    }
    return (NSInteger)self.librarySections.count;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicGridCell* cell = (MosaicGridCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:@"MosaicGridCell"
                                  forIndexPath:indexPath];
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    if (entry == nil) {
        return cell;
    }
    cell.entry = entry;
    cell.iconView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    cell.nameLabel.text = entry.name;
    [cell.deleteBadge removeTarget:nil
                           action:NULL
                 forControlEvents:UIControlEventAllEvents];
    [cell.deleteBadge addTarget:self
                         action:@selector(deleteBadgeTapped:)
               forControlEvents:UIControlEventTouchUpInside];
    cell.jiggling = self.jiggleMode;
    return cell;
}

- (UICollectionReusableView*)collectionView:(UICollectionView*)collectionView
           viewForSupplementaryElementOfKind:(NSString*)kind
                                 atIndexPath:(NSIndexPath*)indexPath {
    MosaicSectionHeaderView* header = (MosaicSectionHeaderView*)[collectionView
        dequeueReusableSupplementaryViewOfKind:kind
                                      withReuseIdentifier:@"MosaicSectionHeader"
                                      forIndexPath:indexPath];
    if (self.jiggleMode) {
        header.titleLabel.text = @"ORDINE PERSONALIZZATO";
    } else {
        header.titleLabel.text = self.librarySections[indexPath.section][@"title"];
    }
    return header;
}

- (void)collectionView:(UICollectionView*)collectionView
       willDisplayCell:(UICollectionViewCell*)cell
    forItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)indexPath;
    MosaicGridCell* gridCell = (MosaicGridCell*)cell;
    gridCell.jiggling = self.jiggleMode;
}

#pragma mark - Collection view delegate

- (void)collectionView:(UICollectionView*)collectionView
    didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    if (self.jiggleMode) {
        return;
    }
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    if (entry == nil) {
        return;
    }
    MOSAICTapAction tapAction = (MOSAICTapAction)[NSUserDefaults.standardUserDefaults
        integerForKey:kTapActionKey];
    if (tapAction == MOSAICTapActionDetails) {
        [self showDetailForEntry:entry];
    } else {
        [self launchEntry:entry];
    }
}

- (nullable UIContextMenuConfiguration*)collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath
                                         point:(CGPoint)point {
    (void)collectionView;
    (void)point;
    if (self.jiggleMode || [self entryAtIndexPath:indexPath] == nil) {
        return nil;
    }
    if (!MOSAICBoolSetting(kLongPressMenuKey, YES)) {
        return nil;
    }
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];

    UIAction* run = [UIAction actionWithTitle:@"Apri"
                                        image:[UIImage systemImageNamed:@"play.fill"]
                                   identifier:nil
                                      handler:^(UIAction* action) {
        (void)action;
        [self launchEntry:entry];
    }];
    UIAction* details = [UIAction actionWithTitle:@"Dettagli"
                                            image:[UIImage systemImageNamed:@"info.circle"]
                                       identifier:nil
                                          handler:^(UIAction* action) {
        (void)action;
        [self showDetailForEntry:entry];
    }];
    UIAction* edit = [UIAction actionWithTitle:@"Modifica schermata"
                                         image:[UIImage systemImageNamed:@"paintbrush"]
                                    identifier:nil
                                       handler:^(UIAction* action) {
        (void)action;
        [self enterJiggleMode];
    }];
    UIAction* remove = [UIAction actionWithTitle:@"Elimina"
                                           image:[UIImage systemImageNamed:@"trash"]
                                      identifier:nil
                                         handler:^(UIAction* action) {
        (void)action;
        [self confirmDeleteEntry:entry];
    }];
    remove.attributes = UIMenuElementAttributesDestructive;

    return [UIContextMenuConfiguration configurationWithIdentifier:nil
                                                    previewProvider:nil
                                                     actionProvider:^UIMenu*(NSArray* elements) {
        (void)elements;
        return [UIMenu menuWithChildren:@[ run, details, edit, remove ]];
    }];
}

#pragma mark - Drag & drop

- (nullable UIDragPreviewParameters*)collectionView:(UICollectionView*)collectionView
    dragPreviewParametersForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicGridCell* cell = (MosaicGridCell*)[collectionView cellForItemAtIndexPath:indexPath];
    if (![cell isKindOfClass:MosaicGridCell.class]) {
        return nil;
    }
    UIDragPreviewParameters* parameters = [[UIDragPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    // The system otherwise snapshots the full transparent collection cell and
    // composites it against a dark rounded rectangle. Restrict the lifted
    // preview to the icon itself, whose continuous corner radius is already
    // the visual boundary users see in the grid.
    CGRect iconFrame = [cell.contentView convertRect:cell.iconView.bounds
                                             fromView:cell.iconView];
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:iconFrame
                                                        cornerRadius:22];
    return parameters;
}

- (NSArray<UIDragItem*>*)collectionView:(UICollectionView*)collectionView
    itemsForBeginningDragSession:(id<UIDragSession>)session
                 atIndexPath:(NSIndexPath*)indexPath {
    (void)session;
    if ([self entryAtIndexPath:indexPath] == nil ||
        (!self.jiggleMode && self.librarySections.count != 1)) {
        return @[];
    }
    // Reordering only makes sense in the custom order, without an active
    // search filter (same constraint as the iOS home screen).
    if (self.sortMode != MOSAICSortModeCustom) {
        return @[];
    }
    if (!MOSAICBoolSetting(kDragReorderKey, YES)) {
        return @[];
    }
    NSString* query = self.searchController.searchBar.text;
    if (query.length > 0) {
        return @[];
    }
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    NSItemProvider* provider = [[NSItemProvider alloc] initWithObject:entry.entryID];
    UIDragItem* item = [[UIDragItem alloc] initWithItemProvider:provider];
    item.localObject = entry;
    self.draggingEntry = entry;
    self.lastDropDestination = indexPath;
    return @[ item ];
}

- (UICollectionViewDropProposal*)collectionView:(UICollectionView*)collectionView
                                dropSessionDidUpdate:(id<UIDropSession>)session
                            withDestinationIndexPath:(nullable NSIndexPath*)destinationIndexPath {
    (void)destinationIndexPath;
    // In the grouped library view a drop could target a different section
    // while the model still used one flat order, which made UIKit assert when
    // the finger was lifted. Editing mode intentionally flattens the canvas,
    // just like the iPad home screen, so cross-group moves are safe there.
    if (!session.localDragSession ||
        (!self.jiggleMode && self.librarySections.count != 1)) {
        return [[UICollectionViewDropProposal alloc]
            initWithDropOperation:UIDropOperationForbidden];
    }
    return [[UICollectionViewDropProposal alloc]
        initWithDropOperation:UIDropOperationMove
                       intent:UICollectionViewDropIntentInsertAtDestinationIndexPath];
}

- (void)collectionView:(UICollectionView*)collectionView
       performDropWithCoordinator:(id<UICollectionViewDropCoordinator>)coordinator {
    // Canonical reorder pattern: compute the destination from the drop
    // coordinator, move the item in the model and animate the cell. The model
    // is NOT mutated during hover (live reordering is skipped on purpose: it
    // fought the destination tracking and the icons never moved).
    id<UICollectionViewDropItem> dropItem = coordinator.items.firstObject;
    if (dropItem == nil) {
        return;
    }
    MOSAICLibraryEntry* entry = dropItem.dragItem.localObject;
    if (![entry isKindOfClass:[MOSAICLibraryEntry class]]) {
        return;
    }
    NSUInteger sourceIndex = [self.entries indexOfObject:entry];
    if (sourceIndex == NSNotFound) {
        return;
    }

    if (coordinator.destinationIndexPath.section != 0) {
        return;
    }
    NSInteger target = coordinator.destinationIndexPath
        ? (NSInteger)coordinator.destinationIndexPath.item
        : (NSInteger)sourceIndex;
    target = MAX(0, MIN(target, (NSInteger)self.entries.count));

    if ((NSInteger)sourceIndex != target) {
        [self.entries removeObjectAtIndex:sourceIndex];
        if ((NSInteger)sourceIndex < target) {
            target -= 1;
        }
        target = MAX(0, MIN(target, (NSInteger)self.entries.count));
        [self.entries insertObject:entry atIndex:(NSUInteger)target];
        [collectionView performBatchUpdates:^{
            [collectionView moveItemAtIndexPath:
                [NSIndexPath indexPathForItem:(NSInteger)sourceIndex inSection:0]
                                    toIndexPath:[NSIndexPath indexPathForItem:target inSection:0]];
        } completion:nil];
    }

    [coordinator dropItem:dropItem.dragItem
        toItemAtIndexPath:[NSIndexPath indexPathForItem:target inSection:0]];
    self.draggingEntry = nil;
    self.lastDropDestination = nil;
    [MOSAICLibraryManager.sharedManager reorderApps:self.entries];
}

- (void)collectionView:(UICollectionView*)collectionView
    dropSessionDidEnd:(id<UIDropSession>)session {
    (void)collectionView;
    (void)session;
    self.draggingEntry = nil;
    self.lastDropDestination = nil;
}

#pragma mark - Jiggle mode

- (void)enterJiggleMode {
    self.jiggleMode = YES;
    // Editing must always expose the complete library.  A filter selected in
    // the normal view must never silently hide apps from the Home-like editor.
    self.compatibilityFilter = MOSAICCompatibilityFilterAll;
    self.searchController.searchBar.text = @"";
    if (self.sortMode != MOSAICSortModeCustom) {
        [self setSortMode:MOSAICSortModeCustom];
    } else {
        [self applySortAndReload];
    }
    self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
    // Editing behaves like the iPad home screen: all apps share one canvas,
    // even when the normal library view is grouped by compatibility state.
    [self.collectionView reloadData];
    for (MosaicGridCell* cell in self.collectionView.visibleCells) {
        cell.jiggling = YES;
    }
    UIBarButtonItem* done = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                             target:self
                             action:@selector(exitJiggleMode)];
    self.navigationItem.rightBarButtonItems = @[ done ];
}

- (void)exitJiggleMode {
    self.jiggleMode = NO;
    for (MosaicGridCell* cell in self.collectionView.visibleCells) {
        cell.jiggling = NO;
    }
    [self applySortAndReload];
    [self buildNavigationItems];
}

- (void)editScreenRequested {
    // Settings asked to edit the home screen: dismiss it (if still up) and
    // start jiggle mode.
    if (self.presentedViewController) {
        [self dismissViewControllerAnimated:YES completion:^{
            [self enterJiggleMode];
        }];
    } else {
        [self enterJiggleMode];
    }
}

- (void)deleteBadgeTapped:(UIButton*)sender {
    MosaicGridCell* cell = (MosaicGridCell*)sender.superview;
    while (cell != nil && ![cell isKindOfClass:MosaicGridCell.class]) {
        cell = (MosaicGridCell*)cell.superview;
    }
    MOSAICLibraryEntry* entry = [cell isKindOfClass:MosaicGridCell.class] ? cell.entry : nil;
    if (entry == nil) {
        return;
    }
    [self confirmDeleteEntry:entry];
}

- (void)confirmDeleteEntry:(MOSAICLibraryEntry*)entry {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Elimina app"
                         message:[NSString stringWithFormat:
                             @"Vuoi rimuovere \"%@\" dalla libreria?", entry.name]
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Elimina"
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [MOSAICLibraryManager.sharedManager removeEntry:entry];
        [self applySortAndReload];
        if (self.jiggleMode && self.entries.count == 0) {
            [self exitJiggleMode];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Detail sheet

- (void)showDetailForEntry:(MOSAICLibraryEntry*)entry {
    MosaicAppDetailSheet* sheet = [[MosaicAppDetailSheet alloc] initWithEntry:entry];
    sheet.delegate = self;
    UINavigationController* navigation =
        [[UINavigationController alloc] initWithRootViewController:sheet];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    if (navigation.sheetPresentationController) {
        navigation.sheetPresentationController.detents = @[
            [UISheetPresentationControllerDetent mediumDetent],
            [UISheetPresentationControllerDetent largeDetent],
        ];
        navigation.sheetPresentationController.prefersGrabberVisible = YES;
    }
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didRequestRun:(MOSAICLibraryEntry*)entry {
    [self dismissViewControllerAnimated:YES completion:^{
        [self launchEntry:entry];
    }];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didRequestDelete:(MOSAICLibraryEntry*)entry {
    [MOSAICLibraryManager.sharedManager removeEntry:entry];
    [self dismissViewControllerAnimated:YES completion:^{
        [self applySortAndReload];
    }];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didFinishAOTBuild:(MOSAICLibraryEntry*)entry {
    (void)sheet;
    (void)entry;
    [self applySortAndReload];
}

#pragma mark - Launch

- (nullable MOSAICLibraryEntry*)automationEntryForBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) {
        return nil;
    }
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.bundleIdentifier isEqualToString:bundleIdentifier]) {
            return entry;
        }
    }
    return nil;
}

- (void)recordAutomationFailure:(NSString*)message bundleIdentifier:(NSString*)bundleIdentifier {
    NSString* logID = [MOSAICLogManager.sharedManager
        beginSessionForApp:bundleIdentifier.length > 0 ? bundleIdentifier : @"Mosaic automation"
                 appVersion:nil
           bundleIdentifier:bundleIdentifier];
    [MOSAICLogManager.sharedManager appendLine:message toSession:logID];
    [MOSAICLogManager.sharedManager endSession:logID outcome:@"Automazione non riuscita"];
}

- (void)launchAutomationEntry:(MOSAICLibraryEntry*)entry
           bundleIdentifier:(NSString*)bundleIdentifier {
    if (entry == nil) {
        [self recordAutomationFailure:
            [NSString stringWithFormat:@"[MosaicAutomation] bundle non trovato: %@",
             bundleIdentifier ?: @"(vuoto)"]
             bundleIdentifier:bundleIdentifier];
        return;
    }
    [self applySortAndReload];
    [self launchEntry:entry];
}

- (void)runAutomationForBundleIdentifier:(NSString* _Nullable)bundleIdentifier
                              importPath:(NSString* _Nullable)importPath {
    if (importPath.length == 0) {
        [self launchAutomationEntry:
            [self automationEntryForBundleIdentifier:bundleIdentifier]
                   bundleIdentifier:bundleIdentifier];
        return;
    }

    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* sourceURL = [importPath hasPrefix:@"/"]
        ? [NSURL fileURLWithPath:importPath]
        : [documents URLByAppendingPathComponent:importPath];
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported =
            [manager importBundlesAtURLs:@[ sourceURL ] errors:&errors progress:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self applySortAndReload];
            MOSAICLibraryEntry* entry =
                [self automationEntryForBundleIdentifier:bundleIdentifier];
            if (entry == nil && bundleIdentifier.length == 0) {
                entry = imported.firstObject;
            }
            if (entry == nil) {
                NSString* details = errors.firstObject.localizedDescription ?:
                    [NSString stringWithFormat:@"importazione completata senza un bundle avviabile: %@",
                     sourceURL.path];
                [self recordAutomationFailure:
                    [NSString stringWithFormat:@"[MosaicAutomation] %@", details]
                    bundleIdentifier:bundleIdentifier];
                return;
            }
            [self launchAutomationEntry:entry bundleIdentifier:bundleIdentifier];
        });
    });
}

- (void)launchEntry:(MOSAICLibraryEntry*)entry {
    if (self.executing || self.launchPreparationInFlight) {
        return;
    }
    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
    NSString* bundlePath = bundleURL.path;
    self.launchPreparationInFlight = YES;

    // Keep the potentially expensive Mach-O/dependency inspection off the
    // main thread.  The launcher consumes the same live plan exposed by the
    // detail sheet, so the library cannot drift into a different decision.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* planError = nil;
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &planError);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.launchPreparationInFlight = NO;
            if (plan == nil) {
                UIAlertController* failed = [UIAlertController
                    alertControllerWithTitle:@"Analisi di avvio non riuscita"
                                     message:planError.localizedDescription ?:
                                         @"Mosaic non ha potuto analizzare il bundle."
                              preferredStyle:UIAlertControllerStyleAlert];
                [failed addAction:[UIAlertAction actionWithTitle:@"OK"
                                                            style:UIAlertActionStyleCancel
                                                          handler:nil]];
                [self presentViewController:failed animated:YES completion:nil];
                return;
            }

            NSDictionary* analysis = plan[@"analysis"];
            if (![analysis[@"architectureSupported"] boolValue]) {
                NSString* reason = analysis[@"reason"] ?:
                    @"Questa app non contiene una slice ARM64/ARM64e eseguibile su iPad.";
                UIAlertController* unsupported = [UIAlertController
                    alertControllerWithTitle:@"App non supportata"
                                     message:reason
                              preferredStyle:UIAlertControllerStyleAlert];
                [unsupported addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                 style:UIAlertActionStyleCancel
                                                               handler:nil]];
                [self presentViewController:unsupported animated:YES completion:nil];
                return;
            }

            if (![plan[@"available"] boolValue] &&
                ![plan[@"requiresPreparation"] boolValue]) {
                NSString* reason = plan[@"rationale"] ?:
                    @"Nessun provider di esecuzione è disponibile su questo dispositivo.";
                UIAlertController* unavailable = [UIAlertController
                    alertControllerWithTitle:@"Avvio non disponibile"
                                     message:reason
                              preferredStyle:UIAlertControllerStyleAlert];
                [unavailable addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                 style:UIAlertActionStyleCancel
                                                               handler:nil]];
                [self presentViewController:unavailable animated:YES completion:nil];
                return;
            }

            [self continueLaunchEntry:entry bundleURL:bundleURL plan:plan];
        });
    });
}

- (void)continueLaunchEntry:(MOSAICLibraryEntry*)entry
                  bundleURL:(NSURL*)bundleURL
                       plan:(NSDictionary*)plan {
    // The current iOS launcher is the signed, file-backed AOT runner.  Do not
    // claim to execute a provider that this path cannot actually consume.
    if (![plan[@"provider"] isEqualToString:@"AOT"]) {
        UIAlertController* unavailable = [UIAlertController
            alertControllerWithTitle:@"Provider non supportato"
                             message:@"Il runner iOS corrente esegue applicazioni tramite immagini AOT firmate."
                      preferredStyle:UIAlertControllerStyleAlert];
        [unavailable addAction:[UIAlertAction actionWithTitle:@"OK"
                                                         style:UIAlertActionStyleCancel
                                                       handler:nil]];
        [self presentViewController:unavailable animated:YES completion:nil];
        return;
    }

    if ([plan[@"requiresPreparation"] boolValue] ||
        ![MOSAICLibraryManager.sharedManager isAOTReady:entry]) {
        NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
        BOOL automaticAOT = [defaults objectForKey:@"MOSAICAutomaticAOT"]
            ? [defaults boolForKey:@"MOSAICAutomaticAOT"] : YES;
        if (!automaticAOT) {
            UIAlertController* disabled = [UIAlertController
                alertControllerWithTitle:@"Preparazione automatica disattivata"
                                 message:@"Attiva “Preparazione AOT automatica” nelle impostazioni Esecuzione oppure usa “Prepara AOT” dal dettaglio dell'app."
                          preferredStyle:UIAlertControllerStyleAlert];
            [disabled addAction:[UIAlertAction actionWithTitle:@"OK"
                                                         style:UIAlertActionStyleCancel
                                                       handler:nil]];
            [self presentViewController:disabled animated:YES completion:nil];
            return;
        }
        UIAlertController* preparing = [UIAlertController
            alertControllerWithTitle:@"Preparazione automatica"
                             message:@"Mosaic sta preparando l'immagine AOT. Puoi continuare a usare l'app mentre lavora."
                      preferredStyle:UIAlertControllerStyleAlert];
        UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
            initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
        spinner.translatesAutoresizingMaskIntoConstraints = NO;
        [preparing.view addSubview:spinner];
        [spinner.centerXAnchor constraintEqualToAnchor:preparing.view.centerXAnchor].active = YES;
        [spinner.bottomAnchor constraintEqualToAnchor:preparing.view.bottomAnchor constant:-18].active = YES;
        [spinner startAnimating];
        __block BOOL cancelled = NO;
        [preparing addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                                       style:UIAlertActionStyleCancel
                                                     handler:^(UIAlertAction* action) {
            (void)action;
            cancelled = YES;
        }]];
        [self presentViewController:preparing animated:YES completion:nil];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSError* error = nil;
            BOOL prepared = MOSAICBuildAOTImage(bundleURL.path, &error);
            dispatch_async(dispatch_get_main_queue(), ^{
                [preparing dismissViewControllerAnimated:YES completion:^{
                    if (cancelled) {
                        return;
                    }
                    if (!prepared) {
                        UIAlertController* failed = [UIAlertController
                            alertControllerWithTitle:@"Preparazione non riuscita"
                                             message:error.localizedDescription ?: @"Mosaic non ha potuto preparare l'app."
                                      preferredStyle:UIAlertControllerStyleAlert];
                        [failed addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                     style:UIAlertActionStyleCancel
                                                                   handler:nil]];
                        [self presentViewController:failed animated:YES completion:nil];
                        return;
                    }
                    [self applySortAndReload];
                    [self launchEntry:entry];
                }];
            });
        });
        return;
    }
    self.executing = YES;
    MosaicGuestConsoleController* console =
        [[MosaicGuestConsoleController alloc] initWithBundlePath:bundleURL.path
                                                        appName:entry.name
                                                     appVersion:entry.version
                                               bundleIdentifier:entry.bundleIdentifier];
    UINavigationController* navigation =
        [[UINavigationController alloc] initWithRootViewController:console];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    navigation.navigationBar.barStyle = UIBarStyleBlack;
    __weak __typeof__(self) weakSelf = self;
    console.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(self) strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        strongSelf.executing = NO;
        [MOSAICLibraryManager.sharedManager markLaunched:entry duration:result.duration];
        [strongSelf applySortAndReload];
    };
    [self presentViewController:navigation animated:YES completion:nil];
}

#pragma mark - Import

- (void)showImportProgressForTotalItems:(NSUInteger)totalItems {
    (void)totalItems;
    [self.importProgressOverlay removeFromSuperview];

    UIView* overlay = [[UIView alloc] initWithFrame:CGRectZero];
    overlay.translatesAutoresizingMaskIntoConstraints = NO;
    overlay.backgroundColor = [UIColor.systemBackgroundColor colorWithAlphaComponent:0.94];
    overlay.accessibilityViewIsModal = YES;

    UIView* panel = [[UIView alloc] initWithFrame:CGRectZero];
    panel.translatesAutoresizingMaskIntoConstraints = NO;
    panel.backgroundColor = UIColor.secondarySystemBackgroundColor;
    panel.layer.cornerRadius = 16.0;
    [overlay addSubview:panel];

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = @"Importazione in corso";
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.textAlignment = NSTextAlignmentCenter;
    [panel addSubview:title];

    UILabel* status = [[UILabel alloc] initWithFrame:CGRectZero];
    status.translatesAutoresizingMaskIntoConstraints = NO;
    status.text = @"Analisi ed estrazione in corso…";
    status.textColor = UIColor.secondaryLabelColor;
    status.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    status.textAlignment = NSTextAlignmentCenter;
    status.numberOfLines = 0;
    [panel addSubview:status];

    UIProgressView* progressView = [[UIProgressView alloc]
        initWithProgressViewStyle:UIProgressViewStyleDefault];
    progressView.translatesAutoresizingMaskIntoConstraints = NO;
    progressView.progress = 0.0;
    [panel addSubview:progressView];

    UILabel* percentage = [[UILabel alloc] initWithFrame:CGRectZero];
    percentage.translatesAutoresizingMaskIntoConstraints = NO;
    percentage.text = @"0%";
    percentage.font = [UIFont monospacedDigitSystemFontOfSize:17.0
                                                         weight:UIFontWeightSemibold];
    percentage.textAlignment = NSTextAlignmentCenter;
    [panel addSubview:percentage];

    [self.view addSubview:overlay];
    [NSLayoutConstraint activateConstraints:@[
        [overlay.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [overlay.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [overlay.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [overlay.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [panel.centerXAnchor constraintEqualToAnchor:overlay.centerXAnchor],
        [panel.centerYAnchor constraintEqualToAnchor:overlay.centerYAnchor],
        [panel.widthAnchor constraintEqualToConstant:320.0],
        [panel.heightAnchor constraintEqualToConstant:170.0],
        [title.topAnchor constraintEqualToAnchor:panel.topAnchor constant:20.0],
        [title.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor constant:16.0],
        [title.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor constant:-16.0],
        [status.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:8.0],
        [status.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor constant:16.0],
        [status.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor constant:-16.0],
        [progressView.topAnchor constraintEqualToAnchor:status.bottomAnchor constant:18.0],
        [progressView.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor constant:24.0],
        [progressView.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor constant:-24.0],
        [percentage.topAnchor constraintEqualToAnchor:progressView.bottomAnchor constant:10.0],
        [percentage.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor constant:16.0],
        [percentage.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor constant:-16.0],
        [percentage.bottomAnchor constraintEqualToAnchor:panel.bottomAnchor constant:-14.0],
    ]];

    self.importProgressOverlay = overlay;
    self.importProgressView = progressView;
    self.importProgressLabel = percentage;
    self.importProgressStatusLabel = status;
}

- (void)updateImportProgressCompletedItems:(NSUInteger)completedItems
                               totalItems:(NSUInteger)totalItems
                      currentItemFraction:(double)currentItemFraction {
    if (totalItems == 0 || self.importProgressView == nil) {
        return;
    }
    double current = MIN(1.0, MAX(0.0, currentItemFraction));
    double fraction = ((double)completedItems + current) / (double)totalItems;
    fraction = MIN(1.0, MAX(0.0, fraction));
    self.importProgressView.progress = (float)fraction;
    self.importProgressLabel.text = [NSString stringWithFormat:@"%d%%",
                                     (int)(fraction * 100.0 + 0.5)];
    if (completedItems < totalItems) {
        self.importProgressStatusLabel.text = totalItems == 1
            ? @"Analisi ed estrazione in corso…"
            : [NSString stringWithFormat:@"Elemento %lu di %lu",
                (unsigned long)(completedItems + 1), (unsigned long)totalItems];
    } else {
        self.importProgressStatusLabel.text = @"Importazione completata";
    }
}

- (void)hideImportProgress {
    [self.importProgressOverlay removeFromSuperview];
    self.importProgressOverlay = nil;
    self.importProgressView = nil;
    self.importProgressLabel = nil;
    self.importProgressStatusLabel = nil;
}

- (void)addApplicationTapped {
    NSArray<UTType*>* types = @[UTTypeItem];
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types];
    picker.delegate = self;
    picker.allowsMultipleSelection = YES;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    [self importExternalURLs:urls];
}

- (void)importExternalURLs:(NSArray<NSURL*>*)urls {
    if (urls.count == 0) {
        return;
    }

    [self showImportProgressForTotalItems:urls.count];

    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported =
            [MOSAICLibraryManager.sharedManager importBundlesAtURLs:urls
                                                               errors:&errors
                                                             progress:^(NSUInteger completedItems,
                                                                        NSUInteger totalItems,
                                                                        double currentItemFraction) {
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong __typeof__(weakSelf) progressSelf = weakSelf;
                if (progressSelf == nil) {
                    return;
                }
                [progressSelf updateImportProgressCompletedItems:completedItems
                                                     totalItems:totalItems
                                            currentItemFraction:currentItemFraction];
            });
        }];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            [strongSelf hideImportProgress];
            [strongSelf applySortAndReload];
            [strongSelf presentImportResultForEntries:imported errors:errors];
        });
    });
}

- (void)presentImportResultForEntries:(NSArray<MOSAICLibraryEntry*>*)imported
                               errors:(NSArray<NSError*>*)errors {
    if (imported.count > 0 && errors.count == 0) {
        UIAlertController* success = [UIAlertController
            alertControllerWithTitle:@"Import completato"
                             message:[NSString stringWithFormat:
                                 @"%lu app importate nella libreria.",
                                 (unsigned long)imported.count]
                      preferredStyle:UIAlertControllerStyleAlert];
        [success addAction:[UIAlertAction actionWithTitle:@"OK"
                                                    style:UIAlertActionStyleCancel
                                                  handler:nil]];
        [self presentViewController:success animated:YES completion:nil];
        return;
    }

    NSMutableString* detail = [NSMutableString string];
    if (imported.count > 0) {
        [detail appendFormat:@"Importate %lu app.\n", (unsigned long)imported.count];
    }
    for (NSError* error in errors) {
        [detail appendFormat:@"• %@\n", error.localizedDescription ?: @"Errore sconosciuto"];
    }
    if (detail.length == 0) {
        [detail appendString:@"Mosaic non ha potuto importare gli elementi selezionati."];
    }
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:imported.count > 0 ? @"Import parziale" : @"Import non riuscito"
                         message:detail
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    (void)controller;
}

#pragma mark - Search

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    (void)searchController;
    [self applySortAndReload];
}

#pragma mark - Store

- (void)openStore {
    MosaicStoreController* store = [[MosaicStoreController alloc] init];
    [self.navigationController pushViewController:store animated:YES];
}

#pragma mark - Settings

- (void)openSettings {
    // Settings are split into categories with a sidebar on the left (iPad),
    // collapsing to a push navigation on iPhone.
    MosaicSettingsSidebarController* sidebar = [[MosaicSettingsSidebarController alloc] init];
    UINavigationController* sidebarNav =
        [[UINavigationController alloc] initWithRootViewController:sidebar];

    MosaicSettingsController* detail =
        [[MosaicSettingsController alloc] initWithCategory:MOSAICSettingsCategoryInteraction];
    UINavigationController* detailNav =
        [[UINavigationController alloc] initWithRootViewController:detail];

    UISplitViewController* split = [[UISplitViewController alloc] init];
    split.primaryBackgroundStyle = UISplitViewControllerBackgroundStyleSidebar;
    split.preferredDisplayMode = UISplitViewControllerDisplayModeOneBesideSecondary;
    split.viewControllers = @[ sidebarNav, detailNav ];
    split.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:split animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
