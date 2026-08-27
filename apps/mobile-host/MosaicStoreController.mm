/*
 * Mosaic — Mac App Store frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Visual UIKit discovery surface backed by public Mac App Store
 *         rankings, search and app metadata. Authentication remains capability
 *         gated and no Apple Account password is requested or stored.
 *
 * Changelog:
 *   2026-08-27: Add ranked discovery shelves, real artwork and rich app details.
 */
#import "MosaicStoreController.h"

#import "MosaicStoreAppDetailController.h"
#import "MosaicStoreClient.h"

#include <mosaic/store/StoreProvider.h>

NS_ASSUME_NONNULL_BEGIN

static NSTimeInterval const kMOSAICStoreSearchDelay = 0.25;
static NSString* const kMOSAICStoreAppCellIdentifier = @"MosaicStoreAppCell";
static NSString* const kMOSAICStoreSectionHeaderIdentifier = @"MosaicStoreSectionHeader";
static NSString* const kMOSAICStoreSectionHeaderKind = @"MosaicStoreSectionHeaderKind";

#pragma mark - App cell

@interface MosaicStoreAppCell : UICollectionViewCell
@property(nonatomic, strong) UILabel* rankLabel;
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UILabel* sellerLabel;
@property(nonatomic, strong) UILabel* priceLabel;
@property(nonatomic, copy, nullable) NSString* representedIdentifier;
@end

@implementation MosaicStoreAppCell

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) {
        return nil;
    }

    self.contentView.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.contentView.layer.cornerRadius = 16;
    self.contentView.layer.cornerCurve = kCACornerCurveContinuous;

    self.rankLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.rankLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.rankLabel.font = [UIFont monospacedDigitSystemFontOfSize:16 weight:UIFontWeightSemibold];
    self.rankLabel.textColor = UIColor.secondaryLabelColor;
    self.rankLabel.textAlignment = NSTextAlignmentCenter;
    [self.contentView addSubview:self.rankLabel];

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.clipsToBounds = YES;
    self.iconView.layer.cornerRadius = 16;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconView.backgroundColor = UIColor.tertiarySystemBackgroundColor;
    self.iconView.image = [UIImage systemImageNamed:@"macwindow"];
    [self.contentView addSubview:self.iconView];

    self.nameLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.numberOfLines = 2;
    [self.contentView addSubview:self.nameLabel];

    self.sellerLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.sellerLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.sellerLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    self.sellerLabel.adjustsFontForContentSizeCategory = YES;
    self.sellerLabel.textColor = UIColor.secondaryLabelColor;
    self.sellerLabel.numberOfLines = 1;
    [self.contentView addSubview:self.sellerLabel];

    self.priceLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.priceLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.priceLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    self.priceLabel.textColor = UIColor.tintColor;
    self.priceLabel.backgroundColor = UIColor.tertiarySystemFillColor;
    self.priceLabel.textAlignment = NSTextAlignmentCenter;
    self.priceLabel.layer.cornerRadius = 13;
    self.priceLabel.layer.masksToBounds = YES;
    [self.contentView addSubview:self.priceLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.rankLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:8],
        [self.rankLabel.centerYAnchor constraintEqualToAnchor:self.contentView.centerYAnchor],
        [self.rankLabel.widthAnchor constraintEqualToConstant:28],

        [self.iconView.leadingAnchor constraintEqualToAnchor:self.rankLabel.trailingAnchor constant:4],
        [self.iconView.centerYAnchor constraintEqualToAnchor:self.contentView.centerYAnchor],
        [self.iconView.widthAnchor constraintEqualToConstant:68],
        [self.iconView.heightAnchor constraintEqualToConstant:68],

        [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.iconView.trailingAnchor constant:12],
        [self.nameLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.priceLabel.leadingAnchor constant:-10],
        [self.nameLabel.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:15],

        [self.sellerLabel.leadingAnchor constraintEqualToAnchor:self.nameLabel.leadingAnchor],
        [self.sellerLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.priceLabel.leadingAnchor constant:-10],
        [self.sellerLabel.topAnchor constraintEqualToAnchor:self.nameLabel.bottomAnchor constant:4],

        [self.priceLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-12],
        [self.priceLabel.centerYAnchor constraintEqualToAnchor:self.contentView.centerYAnchor],
        [self.priceLabel.widthAnchor constraintGreaterThanOrEqualToConstant:58],
        [self.priceLabel.heightAnchor constraintEqualToConstant:26],
    ]];
    return self;
}

- (void)prepareForReuse {
    [super prepareForReuse];
    self.representedIdentifier = nil;
    self.rankLabel.text = @"";
    self.iconView.image = [UIImage systemImageNamed:@"macwindow"];
    self.nameLabel.text = @"";
    self.sellerLabel.text = @"";
    self.priceLabel.text = @"";
}

@end

#pragma mark - Section header

@interface MosaicStoreSectionHeaderView : UICollectionReusableView
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* subtitleLabel;
@end

@implementation MosaicStoreSectionHeaderView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) {
        return nil;
    }

    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    self.titleLabel.adjustsFontForContentSizeCategory = YES;
    [self addSubview:self.titleLabel];

    self.subtitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subtitleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    self.subtitleLabel.textColor = UIColor.secondaryLabelColor;
    self.subtitleLabel.adjustsFontForContentSizeCategory = YES;
    [self addSubview:self.subtitleLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:3],
        [self.subtitleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.subtitleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.subtitleLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.subtitleLabel.bottomAnchor constraintLessThanOrEqualToAnchor:self.bottomAnchor constant:-2],
    ]];
    return self;
}

@end

#pragma mark - Store controller

@interface MosaicStoreController () <
    UICollectionViewDataSource,
    UICollectionViewDelegate,
    UISearchResultsUpdating>
@property(nonatomic, strong) UICollectionView* collectionView;
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, strong) UISegmentedControl* modeControl;
@property(nonatomic, strong) MosaicStoreClient* client;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* homeSections;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* searchResults;
@property(nonatomic, strong, nullable) NSURLSessionDataTask* searchTask;
@property(nonatomic, strong) NSMutableArray<NSURLSessionDataTask*>* discoveryTasks;
@property(nonatomic, assign) NSUInteger searchGeneration;
@property(nonatomic, assign) BOOL loadingDiscovery;
@property(nonatomic, assign) BOOL loadingSearch;
@property(nonatomic, copy, nullable) NSString* lastErrorMessage;
@end

@implementation MosaicStoreController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.title = @"Store";
    self.homeSections = @[];
    self.searchResults = @[];
    self.discoveryTasks = [NSMutableArray array];

    NSString* country = [NSLocale.currentLocale objectForKey:NSLocaleCountryCode];
    self.client = [[MosaicStoreClient alloc] initWithCountryCode:country ?: @"US"];

    [self buildNavigation];
    [self buildCollectionView];
    [self loadDiscovery];
}

- (void)dealloc {
    [self.searchTask cancel];
    for (NSURLSessionDataTask* task in self.discoveryTasks) {
        [task cancel];
    }
}

#pragma mark - Setup

- (void)buildNavigation {
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;

    self.modeControl = [[UISegmentedControl alloc]
        initWithItems:@[ @"Scopri", @"Acquistate" ]];
    self.modeControl.selectedSegmentIndex = 0;
    [self.modeControl addTarget:self
                         action:@selector(modeChanged:)
               forControlEvents:UIControlEventValueChanged];
    self.navigationItem.titleView = self.modeControl;

    UIBarButtonItem* accountButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"person.crop.circle"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(accountTapped)];
    accountButton.accessibilityLabel = @"Account Apple";
    self.navigationItem.rightBarButtonItem = accountButton;

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = @"Cerca app e giochi per Mac";
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;
}

- (void)buildCollectionView {
    __weak __typeof__(self) weakSelf = self;
    UICollectionViewCompositionalLayout* layout =
        [[UICollectionViewCompositionalLayout alloc] initWithSectionProvider:
            ^NSCollectionLayoutSection*(NSInteger sectionIndex,
                                        id<NSCollectionLayoutEnvironment> environment) {
        (void)sectionIndex;
        (void)environment;
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) {
            return nil;
        }

        NSCollectionLayoutSize* itemSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension fractionalHeightDimension:1.0]];
        NSCollectionLayoutItem* item = [NSCollectionLayoutItem itemWithLayoutSize:itemSize];

        if ([strongSelf isShowingSearchResults]) {
            NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
                sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                       heightDimension:[NSCollectionLayoutDimension absoluteDimension:96]];
            NSCollectionLayoutGroup* group =
                [NSCollectionLayoutGroup horizontalGroupWithLayoutSize:groupSize subitems:@[ item ]];
            NSCollectionLayoutSection* section =
                [NSCollectionLayoutSection sectionWithGroup:group];
            section.interGroupSpacing = 10;
            section.contentInsets = NSDirectionalEdgeInsetsMake(12, 18, 24, 18);
            return section;
        }

        NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension absoluteDimension:340]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:96]];
        NSCollectionLayoutGroup* group =
            [NSCollectionLayoutGroup horizontalGroupWithLayoutSize:groupSize subitems:@[ item ]];
        NSCollectionLayoutSection* section =
            [NSCollectionLayoutSection sectionWithGroup:group];
        section.interGroupSpacing = 12;
        section.orthogonalScrollingBehavior = UICollectionLayoutSectionOrthogonalScrollingBehaviorContinuousGroupLeadingBoundary;
        section.contentInsets = NSDirectionalEdgeInsetsMake(8, 20, 28, 20);

        NSCollectionLayoutSize* headerSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:54]];
        NSCollectionLayoutBoundarySupplementaryItem* header =
            [NSCollectionLayoutBoundarySupplementaryItem
                boundarySupplementaryItemWithLayoutSize:headerSize
                                            elementKind:kMOSAICStoreSectionHeaderKind
                                              alignment:NSRectAlignmentTop];
        section.boundarySupplementaryItems = @[ header ];
        return section;
    }];

    self.collectionView = [[UICollectionView alloc] initWithFrame:CGRectZero
                                             collectionViewLayout:layout];
    self.collectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.alwaysBounceVertical = YES;
    [self.collectionView registerClass:MosaicStoreAppCell.class
            forCellWithReuseIdentifier:kMOSAICStoreAppCellIdentifier];
    [self.collectionView registerClass:MosaicStoreSectionHeaderView.class
             forSupplementaryViewOfKind:kMOSAICStoreSectionHeaderKind
                    withReuseIdentifier:kMOSAICStoreSectionHeaderIdentifier];
    [self.view addSubview:self.collectionView];

    [NSLayoutConstraint activateConstraints:@[
        [self.collectionView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.collectionView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.collectionView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.collectionView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
}

#pragma mark - Discovery

- (void)loadDiscovery {
    if (self.loadingDiscovery) {
        return;
    }
    self.loadingDiscovery = YES;
    self.lastErrorMessage = nil;
    [self updateBackgroundState];

    for (NSURLSessionDataTask* task in self.discoveryTasks) [task cancel];
    [self.discoveryTasks removeAllObjects];

    NSArray<NSDictionary<NSString*, id>*>* definitions = @[
        @{
            @"title" : @"In tendenza",
            @"subtitle" : @"Le app Mac più scaricate nel tuo Store",
            @"chart" : @(MOSAICStoreChartTrending),
        },
        @{
            @"title" : @"Giochi popolari",
            @"subtitle" : @"I giochi gratuiti più scaricati su Mac",
            @"chart" : @(MOSAICStoreChartTopFree),
            @"genre" : @12006,
        },
        @{
            @"title" : @"Produttività",
            @"subtitle" : @"Le app per lavorare più popolari",
            @"chart" : @(MOSAICStoreChartTopFree),
            @"genre" : @12014,
        },
        @{
            @"title" : @"Utility",
            @"subtitle" : @"Strumenti utili per il tuo Mac",
            @"chart" : @(MOSAICStoreChartTopFree),
            @"genre" : @12019,
        },
        @{
            @"title" : @"Top a pagamento",
            @"subtitle" : @"Le app a pagamento più scaricate",
            @"chart" : @(MOSAICStoreChartTopPaid),
        },
    ];

    NSMutableArray* slots = [NSMutableArray arrayWithCapacity:definitions.count];
    for (NSUInteger index = 0; index < definitions.count; ++index) [slots addObject:NSNull.null];

    dispatch_group_t group = dispatch_group_create();
    __block NSError* firstError = nil;
    __weak __typeof__(self) weakSelf = self;

    [definitions enumerateObjectsUsingBlock:^(NSDictionary<NSString*,id>* definition,
                                              NSUInteger index,
                                              BOOL* stop) {
        (void)stop;
        dispatch_group_enter(group);
        MOSAICStoreChart chart = (MOSAICStoreChart)[definition[@"chart"] integerValue];
        NSNumber* genre = [definition[@"genre"] isKindOfClass:NSNumber.class]
            ? definition[@"genre"] : nil;
        NSURLSessionDataTask* task = [self.client fetchChart:chart genreID:genre
            completion:^(NSArray<NSDictionary<NSString*,id>*>* apps, NSError* error) {
            if (apps.count > 0) {
                slots[index] = @{
                    @"title" : definition[@"title"],
                    @"subtitle" : definition[@"subtitle"],
                    @"apps" : apps,
                };
            } else if (firstError == nil && error != nil) {
                firstError = error;
            }
            dispatch_group_leave(group);
        }];
        if (task != nil) [self.discoveryTasks addObject:task];
    }];

    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) return;
        NSMutableArray<NSDictionary<NSString*, id>*>* sections = [NSMutableArray array];
        for (id slot in slots) {
            if ([slot isKindOfClass:NSDictionary.class]) [sections addObject:slot];
        }
        strongSelf.homeSections = sections;
        strongSelf.loadingDiscovery = NO;
        strongSelf.lastErrorMessage = sections.count == 0 ? firstError.localizedDescription : nil;
        [strongSelf.collectionView reloadData];
        [strongSelf.collectionView.collectionViewLayout invalidateLayout];
        [strongSelf updateBackgroundState];
    });
}

#pragma mark - Search

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    if (self.modeControl.selectedSegmentIndex != 0) {
        return;
    }
    NSString* query = [searchController.searchBar.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];

    self.searchGeneration += 1;
    NSUInteger generation = self.searchGeneration;
    [self.searchTask cancel];
    self.searchTask = nil;
    self.lastErrorMessage = nil;

    if (query.length < 2) {
        self.loadingSearch = NO;
        self.searchResults = @[];
        [self.collectionView reloadData];
        [self.collectionView.collectionViewLayout invalidateLayout];
        [self updateBackgroundState];
        return;
    }

    self.loadingSearch = YES;
    self.searchResults = @[];
    [self.collectionView reloadData];
    [self.collectionView.collectionViewLayout invalidateLayout];
    [self updateBackgroundState];

    __weak __typeof__(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(kMOSAICStoreSearchDelay * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil || generation != strongSelf.searchGeneration) {
            return;
        }
        strongSelf.searchTask = [strongSelf.client searchForQuery:query
            completion:^(NSArray<NSDictionary<NSString*,id>*>* apps, NSError* error) {
            if (generation != strongSelf.searchGeneration) {
                return;
            }
            strongSelf.searchTask = nil;
            strongSelf.loadingSearch = NO;
            strongSelf.searchResults = apps;
            strongSelf.lastErrorMessage = error.localizedDescription;
            [strongSelf.collectionView reloadData];
            [strongSelf.collectionView.collectionViewLayout invalidateLayout];
            [strongSelf updateBackgroundState];
        }];
    });
}

- (BOOL)isShowingSearchResults {
    if (self.modeControl.selectedSegmentIndex != 0) return NO;
    NSString* query = [self.searchController.searchBar.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return query.length >= 2;
}

#pragma mark - Modes and capabilities

- (void)modeChanged:(UISegmentedControl*)sender {
    self.searchGeneration += 1;
    [self.searchTask cancel];
    self.searchTask = nil;
    self.loadingSearch = NO;
    self.searchResults = @[];
    self.lastErrorMessage = nil;

    BOOL discover = sender.selectedSegmentIndex == 0;
    self.searchController.searchBar.userInteractionEnabled = discover;
    self.searchController.searchBar.alpha = discover ? 1.0 : 0.45;
    if (!discover) self.searchController.searchBar.text = @"";

    [self.collectionView reloadData];
    [self.collectionView.collectionViewLayout invalidateLayout];
    [self updateBackgroundState];
    if (discover && self.homeSections.count == 0) [self loadDiscovery];
}

- (void)accountTapped {
    const mosaic::store::StoreCapabilities capabilities =
        mosaic::store::catalogOnlyCapabilities();
    NSString* diagnostic = [NSString stringWithUTF8String:capabilities.diagnostic.c_str()] ?:
        @"Backend Store autenticato non disponibile.";
    NSString* message = [NSString stringWithFormat:
        @"%@\n\nMosaic non richiede né conserva la password del tuo Account Apple. "
         "Gli acquisti e i download verranno abilitati soltanto quando un provider "
         "autenticato può completare l'intero flusso Apple.", diagnostic];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Account Apple"
                         message:message
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Data source

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    if (self.modeControl.selectedSegmentIndex != 0) return 0;
    if ([self isShowingSearchResults]) return self.searchResults.count > 0 ? 1 : 0;
    return (NSInteger)self.homeSections.count;
}

- (NSInteger)collectionView:(UICollectionView*)collectionView
     numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    if ([self isShowingSearchResults]) {
        return section == 0 ? (NSInteger)self.searchResults.count : 0;
    }
    if (section < 0 || section >= (NSInteger)self.homeSections.count) return 0;
    NSArray* apps = self.homeSections[(NSUInteger)section][@"apps"];
    return [apps isKindOfClass:NSArray.class] ? (NSInteger)apps.count : 0;
}

- (nullable NSDictionary<NSString*, id>*)appAtIndexPath:(NSIndexPath*)indexPath {
    if ([self isShowingSearchResults]) {
        if (indexPath.section != 0 || indexPath.item < 0 ||
            indexPath.item >= (NSInteger)self.searchResults.count) return nil;
        return self.searchResults[(NSUInteger)indexPath.item];
    }
    if (indexPath.section < 0 || indexPath.section >= (NSInteger)self.homeSections.count) return nil;
    NSArray* apps = self.homeSections[(NSUInteger)indexPath.section][@"apps"];
    if (![apps isKindOfClass:NSArray.class] || indexPath.item < 0 ||
        indexPath.item >= (NSInteger)apps.count) return nil;
    return apps[(NSUInteger)indexPath.item];
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicStoreAppCell* cell = (MosaicStoreAppCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:kMOSAICStoreAppCellIdentifier
                                  forIndexPath:indexPath];
    NSDictionary<NSString*, id>* app = [self appAtIndexPath:indexPath];
    if (app == nil) return cell;

    NSNumber* adamID = [app[@"adamID"] isKindOfClass:NSNumber.class] ? app[@"adamID"] : nil;
    NSString* identifier = adamID.stringValue ?: [NSString stringWithFormat:@"%ld:%ld",
        (long)indexPath.section, (long)indexPath.item];
    cell.representedIdentifier = identifier;

    NSNumber* rank = [app[@"rank"] isKindOfClass:NSNumber.class] ? app[@"rank"] : nil;
    cell.rankLabel.text = rank != nil ? rank.stringValue : @"";
    cell.rankLabel.hidden = rank == nil;
    cell.nameLabel.text = [app[@"name"] isKindOfClass:NSString.class] ? app[@"name"] : @"App";
    cell.sellerLabel.text = [app[@"seller"] isKindOfClass:NSString.class] ? app[@"seller"] : @"";
    NSString* price = [app[@"price"] isKindOfClass:NSString.class] ? app[@"price"] : nil;
    cell.priceLabel.text = price.length > 0 ? price : @"Vedi";
    cell.iconView.image = [UIImage systemImageNamed:@"macwindow"];

    NSString* artwork = [app[@"artwork"] isKindOfClass:NSString.class] ? app[@"artwork"] : nil;
    __weak MosaicStoreAppCell* weakCell = cell;
    [self.client loadImageAtURLString:artwork completion:^(UIImage* image) {
        MosaicStoreAppCell* strongCell = weakCell;
        if (strongCell != nil && image != nil &&
            [strongCell.representedIdentifier isEqualToString:identifier]) {
            strongCell.iconView.image = image;
        }
    }];
    return cell;
}

- (UICollectionReusableView*)collectionView:(UICollectionView*)collectionView
           viewForSupplementaryElementOfKind:(NSString*)kind
                                 atIndexPath:(NSIndexPath*)indexPath {
    MosaicStoreSectionHeaderView* header = (MosaicStoreSectionHeaderView*)[collectionView
        dequeueReusableSupplementaryViewOfKind:kind
                                      withReuseIdentifier:kMOSAICStoreSectionHeaderIdentifier
                                      forIndexPath:indexPath];
    if (indexPath.section >= 0 && indexPath.section < (NSInteger)self.homeSections.count) {
        NSDictionary* section = self.homeSections[(NSUInteger)indexPath.section];
        header.titleLabel.text = section[@"title"];
        header.subtitleLabel.text = section[@"subtitle"];
    }
    return header;
}

#pragma mark - Selection

- (void)collectionView:(UICollectionView*)collectionView
    didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    [collectionView deselectItemAtIndexPath:indexPath animated:YES];
    NSDictionary<NSString*, id>* app = [self appAtIndexPath:indexPath];
    if (app == nil) return;

    MosaicStoreAppDetailController* detail =
        [[MosaicStoreAppDetailController alloc] initWithApp:app client:self.client];
    [self.navigationController pushViewController:detail animated:YES];
}

#pragma mark - Empty/loading states

- (void)updateBackgroundState {
    if (self.modeControl.selectedSegmentIndex == 1) {
        UIContentUnavailableConfiguration* configuration =
            [UIContentUnavailableConfiguration emptyConfiguration];
        configuration.image = [UIImage systemImageNamed:@"person.crop.circle.badge.exclamationmark"];
        configuration.text = @"Acquisti non disponibili";
        configuration.secondaryText =
            @"Il catalogo pubblico è disponibile, ma cronologia acquisti e download "
             "richiedono ancora un provider Apple autenticato.";
        self.collectionView.backgroundView =
            [[UIContentUnavailableView alloc] initWithConfiguration:configuration];
        return;
    }

    if ([self isShowingSearchResults]) {
        if (self.searchResults.count > 0) {
            self.collectionView.backgroundView = nil;
            return;
        }
        UIContentUnavailableConfiguration* configuration = self.loadingSearch
            ? [UIContentUnavailableConfiguration loadingConfiguration]
            : [UIContentUnavailableConfiguration emptyConfiguration];
        if (!self.loadingSearch) {
            configuration.image = [UIImage systemImageNamed:
                self.lastErrorMessage.length > 0 ? @"wifi.exclamationmark" : @"magnifyingglass"];
            configuration.text = self.lastErrorMessage.length > 0
                ? @"Ricerca non disponibile" : @"Nessun risultato";
            configuration.secondaryText = self.lastErrorMessage.length > 0
                ? self.lastErrorMessage : @"Prova con un nome o una parola chiave diversa.";
        }
        self.collectionView.backgroundView =
            [[UIContentUnavailableView alloc] initWithConfiguration:configuration];
        return;
    }

    if (self.homeSections.count > 0) {
        self.collectionView.backgroundView = nil;
        return;
    }

    UIContentUnavailableConfiguration* configuration = self.loadingDiscovery
        ? [UIContentUnavailableConfiguration loadingConfiguration]
        : [UIContentUnavailableConfiguration emptyConfiguration];
    if (!self.loadingDiscovery) {
        configuration.image = [UIImage systemImageNamed:@"bag"];
        configuration.text = @"Mac App Store";
        configuration.secondaryText = self.lastErrorMessage.length > 0
            ? self.lastErrorMessage : @"Le classifiche non sono disponibili in questo momento.";
    }
    self.collectionView.backgroundView =
        [[UIContentUnavailableView alloc] initWithConfiguration:configuration];
}

@end

NS_ASSUME_NONNULL_END
