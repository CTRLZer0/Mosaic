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
 *   2026-08-27: Use current Mac genre IDs and three-row chart groups on iPad.
 */
#import "MosaicStoreController.h"

#import "MosaicStoreAppDetailController.h"
#import "MosaicStoreClient.h"
#import "MosaicLocalization.h"

#include <mosaic/store/StoreProvider.h>

NS_ASSUME_NONNULL_BEGIN

static NSTimeInterval const kMOSAICStoreSearchDelay = 0.25;
static NSString* const kMOSAICStoreAppCellIdentifier = @"MosaicStoreAppCell";
static NSString* const kMOSAICStoreSectionHeaderIdentifier = @"MosaicStoreSectionHeader";
static NSString* const kMOSAICStoreSectionHeaderKind = @"MosaicStoreSectionHeaderKind";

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
    if (!self) return nil;

    self.contentView.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.contentView.layer.cornerRadius = 15;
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
    self.iconView.layer.cornerRadius = 15;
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
    self.priceLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.priceLabel.adjustsFontForContentSizeCategory = YES;
    self.priceLabel.numberOfLines = 1;
    self.priceLabel.lineBreakMode = NSLineBreakByClipping;
    // Keep the acquisition action readable in every appearance. Dynamic fill
    // colors can inherit the host tint on iPad glass/compact presentations,
    // making the whole pill look like an unlabelled blue block.
    self.priceLabel.textColor = UIColor.whiteColor;
    self.priceLabel.backgroundColor = UIColor.systemBlueColor;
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
        [self.iconView.widthAnchor constraintEqualToConstant:66],
        [self.iconView.heightAnchor constraintEqualToConstant:66],
        [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.iconView.trailingAnchor constant:12],
        [self.nameLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.priceLabel.leadingAnchor constant:-10],
        [self.nameLabel.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:13],
        [self.sellerLabel.leadingAnchor constraintEqualToAnchor:self.nameLabel.leadingAnchor],
        [self.sellerLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.priceLabel.leadingAnchor constant:-10],
        [self.sellerLabel.topAnchor constraintEqualToAnchor:self.nameLabel.bottomAnchor constant:3],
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
    self.rankLabel.hidden = NO;
    self.iconView.image = [UIImage systemImageNamed:@"macwindow"];
    self.nameLabel.text = @"";
    self.sellerLabel.text = @"";
    self.priceLabel.text = @"";
}
@end

@interface MosaicStoreSectionHeaderView : UICollectionReusableView
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* subtitleLabel;
@end

@implementation MosaicStoreSectionHeaderView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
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

@interface MosaicStoreController () <UICollectionViewDataSource, UICollectionViewDelegate, UISearchResultsUpdating>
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
    self.title = MOSAICL(@"system_app.store");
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
    for (NSURLSessionDataTask* task in self.discoveryTasks) [task cancel];
}

- (void)buildNavigation {
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    self.modeControl = [[UISegmentedControl alloc] initWithItems:@[ @"Scopri", @"Acquistate" ]];
    self.modeControl.selectedSegmentIndex = 0;
    [self.modeControl addTarget:self action:@selector(modeChanged:) forControlEvents:UIControlEventValueChanged];
    self.navigationItem.titleView = self.modeControl;

    UIBarButtonItem* accountButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"person.crop.circle"]
                style:UIBarButtonItemStylePlain target:self action:@selector(accountTapped)];
    accountButton.accessibilityLabel = MOSAICL(@"store.home.apple_account");
    self.navigationItem.rightBarButtonItem = accountButton;

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = MOSAICL(@"store.home.search_mac_apps_and_games");
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;
}

- (void)buildCollectionView {
    __weak __typeof__(self) weakSelf = self;
    UICollectionViewCompositionalLayout* layout = [[UICollectionViewCompositionalLayout alloc]
        initWithSectionProvider:^NSCollectionLayoutSection*(NSInteger sectionIndex,
                                                            id<NSCollectionLayoutEnvironment> environment) {
        (void)sectionIndex;
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return nil;

        if ([self isShowingSearchResults]) {
            NSCollectionLayoutSize* itemSize = [NSCollectionLayoutSize
                sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                       heightDimension:[NSCollectionLayoutDimension absoluteDimension:90]];
            NSCollectionLayoutItem* item = [NSCollectionLayoutItem itemWithLayoutSize:itemSize];
            NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
                sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                       heightDimension:[NSCollectionLayoutDimension absoluteDimension:90]];
            NSCollectionLayoutGroup* group = [NSCollectionLayoutGroup horizontalGroupWithLayoutSize:groupSize subitems:@[item]];
            NSCollectionLayoutSection* section = [NSCollectionLayoutSection sectionWithGroup:group];
            section.interGroupSpacing = 9;
            section.contentInsets = NSDirectionalEdgeInsetsMake(12, 20, 28, 20);
            return section;
        }

        CGFloat containerWidth = environment.container.effectiveContentSize.width;
        CGFloat groupWidth = MIN(510.0, MAX(360.0, containerWidth * 0.43));
        NSCollectionLayoutSize* itemSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:86]];
        NSCollectionLayoutItem* item = [NSCollectionLayoutItem itemWithLayoutSize:itemSize];
        NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension absoluteDimension:groupWidth]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:274]];
        NSCollectionLayoutGroup* group = [NSCollectionLayoutGroup
            verticalGroupWithLayoutSize:groupSize repeatingSubitem:item count:3];
        group.interItemSpacing = [NSCollectionLayoutSpacing fixedSpacing:8];

        NSCollectionLayoutSection* section = [NSCollectionLayoutSection sectionWithGroup:group];
        section.interGroupSpacing = 12;
        section.orthogonalScrollingBehavior = UICollectionLayoutSectionOrthogonalScrollingBehaviorGroupPaging;
        section.contentInsets = NSDirectionalEdgeInsetsMake(8, 20, 30, 20);

        NSCollectionLayoutSize* headerSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:54]];
        NSCollectionLayoutBoundarySupplementaryItem* header = [NSCollectionLayoutBoundarySupplementaryItem
            boundarySupplementaryItemWithLayoutSize:headerSize
                                        elementKind:kMOSAICStoreSectionHeaderKind
                                          alignment:NSRectAlignmentTop];
        section.boundarySupplementaryItems = @[header];
        return section;
    }];

    self.collectionView = [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:layout];
    self.collectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.alwaysBounceVertical = YES;
    [self.collectionView registerClass:MosaicStoreAppCell.class forCellWithReuseIdentifier:kMOSAICStoreAppCellIdentifier];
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

- (void)loadDiscovery {
    if (self.loadingDiscovery) return;
    self.loadingDiscovery = YES;
    self.lastErrorMessage = nil;
    [self updateBackgroundState];
    for (NSURLSessionDataTask* task in self.discoveryTasks) [task cancel];
    [self.discoveryTasks removeAllObjects];

    NSArray<NSDictionary<NSString*, id>*>* definitions = @[
        @{ @"title": MOSAICL(@"store.home.trending"), @"subtitle": MOSAICL(@"store.home.top_mac_apps_in_your_store"), @"chart": @(MOSAICStoreChartTrending) },
        @{ @"title": MOSAICL(@"store.home.popular_games"), @"subtitle": MOSAICL(@"store.home.top_free_mac_games"), @"chart": @(MOSAICStoreChartTopFree), @"genre": @6014 },
        @{ @"title": MOSAICL(@"store.home.productivity"), @"subtitle": MOSAICL(@"store.home.most_popular_productivity_apps"), @"chart": @(MOSAICStoreChartTopFree), @"genre": @6007 },
        @{ @"title": MOSAICL(@"store.home.utilities"), @"subtitle": MOSAICL(@"store.home.useful_tools_for_your_mac"), @"chart": @(MOSAICStoreChartTopFree), @"genre": @6002 },
        @{ @"title": MOSAICL(@"store.home.photo_video"), @"subtitle": MOSAICL(@"store.home.top_creative_apps"), @"chart": @(MOSAICStoreChartTopFree), @"genre": @6008 },
        @{ @"title": MOSAICL(@"store.home.developers"), @"subtitle": MOSAICL(@"store.home.development_and_debugging_tools"), @"chart": @(MOSAICStoreChartTopFree), @"genre": @6026 },
        @{ @"title": MOSAICL(@"store.home.top_paid"), @"subtitle": MOSAICL(@"store.home.top_paid_apps"), @"chart": @(MOSAICStoreChartTopPaid) },
    ];

    NSMutableArray* slots = [NSMutableArray arrayWithCapacity:definitions.count];
    for (NSUInteger i = 0; i < definitions.count; ++i) [slots addObject:NSNull.null];
    dispatch_group_t group = dispatch_group_create();
    __block NSError* firstError = nil;
    __weak __typeof__(self) weakSelf = self;

    [definitions enumerateObjectsUsingBlock:^(NSDictionary<NSString*,id>* definition, NSUInteger index, BOOL* stop) {
        (void)stop;
        dispatch_group_enter(group);
        MOSAICStoreChart chart = (MOSAICStoreChart)[definition[@"chart"] integerValue];
        NSNumber* genre = [definition[@"genre"] isKindOfClass:NSNumber.class] ? definition[@"genre"] : nil;
        NSURLSessionDataTask* task = [self.client fetchChart:chart genreID:genre completion:^(NSArray<NSDictionary<NSString*,id>*>* apps, NSError* error) {
            if (apps.count > 0) {
                slots[index] = @{ @"title": definition[@"title"], @"subtitle": definition[@"subtitle"], @"apps": apps };
            } else if (firstError == nil && error != nil) {
                firstError = error;
            }
            dispatch_group_leave(group);
        }];
        if (task != nil) [self.discoveryTasks addObject:task];
    }];

    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        NSMutableArray* sections = [NSMutableArray array];
        for (id slot in slots) if ([slot isKindOfClass:NSDictionary.class]) [sections addObject:slot];
        self.homeSections = sections;
        self.loadingDiscovery = NO;
        self.lastErrorMessage = sections.count == 0 ? firstError.localizedDescription : nil;
        [self.collectionView reloadData];
        [self.collectionView.collectionViewLayout invalidateLayout];
        [self updateBackgroundState];
    });
}

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    if (self.modeControl.selectedSegmentIndex != 0) return;
    NSString* query = [searchController.searchBar.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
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
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kMOSAICStoreSearchDelay * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || generation != self.searchGeneration) return;
        self.searchTask = [self.client searchForQuery:query completion:^(NSArray<NSDictionary<NSString*,id>*>* apps, NSError* error) {
            if (generation != self.searchGeneration) return;
            self.searchTask = nil;
            self.loadingSearch = NO;
            self.searchResults = apps;
            self.lastErrorMessage = error.localizedDescription;
            [self.collectionView reloadData];
            [self.collectionView.collectionViewLayout invalidateLayout];
            [self updateBackgroundState];
        }];
    });
}

- (BOOL)isShowingSearchResults {
    if (self.modeControl.selectedSegmentIndex != 0) return NO;
    NSString* query = [self.searchController.searchBar.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return query.length >= 2;
}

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
    const mosaic::store::StoreCapabilities capabilities = mosaic::store::catalogOnlyCapabilities();
    NSString* diagnostic = [NSString stringWithUTF8String:capabilities.diagnostic.c_str()] ?: MOSAICL(@"store.home.auth_backend_unavailable");
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"store.home.apple_account")
        message:MOSAICLF(@"store.home.account_diagnostic_format", diagnostic)
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    if (self.modeControl.selectedSegmentIndex != 0) return 0;
    if ([self isShowingSearchResults]) return self.searchResults.count > 0 ? 1 : 0;
    return (NSInteger)self.homeSections.count;
}

- (NSInteger)collectionView:(UICollectionView*)collectionView numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    if ([self isShowingSearchResults]) return section == 0 ? (NSInteger)self.searchResults.count : 0;
    if (section < 0 || section >= (NSInteger)self.homeSections.count) return 0;
    NSArray* apps = self.homeSections[(NSUInteger)section][@"apps"];
    return [apps isKindOfClass:NSArray.class] ? (NSInteger)apps.count : 0;
}

- (nullable NSDictionary<NSString*, id>*)appAtIndexPath:(NSIndexPath*)indexPath {
    if ([self isShowingSearchResults]) {
        if (indexPath.section != 0 || indexPath.item < 0 || indexPath.item >= (NSInteger)self.searchResults.count) return nil;
        return self.searchResults[(NSUInteger)indexPath.item];
    }
    if (indexPath.section < 0 || indexPath.section >= (NSInteger)self.homeSections.count) return nil;
    NSArray* apps = self.homeSections[(NSUInteger)indexPath.section][@"apps"];
    if (![apps isKindOfClass:NSArray.class] || indexPath.item < 0 || indexPath.item >= (NSInteger)apps.count) return nil;
    return apps[(NSUInteger)indexPath.item];
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicStoreAppCell* cell = (MosaicStoreAppCell*)[collectionView dequeueReusableCellWithReuseIdentifier:kMOSAICStoreAppCellIdentifier forIndexPath:indexPath];
    NSDictionary* app = [self appAtIndexPath:indexPath];
    if (app == nil) return cell;
    NSNumber* adamID = [app[@"adamID"] isKindOfClass:NSNumber.class] ? app[@"adamID"] : nil;
    NSString* identifier = adamID.stringValue ?: [NSString stringWithFormat:@"%ld:%ld", (long)indexPath.section, (long)indexPath.item];
    cell.representedIdentifier = identifier;
    NSNumber* rank = [app[@"rank"] isKindOfClass:NSNumber.class] ? app[@"rank"] : nil;
    cell.rankLabel.text = rank.stringValue ?: @"";
    cell.rankLabel.hidden = rank == nil;
    cell.nameLabel.text = [app[@"name"] isKindOfClass:NSString.class] ? app[@"name"] : MOSAICL(@"store.detail.app");
    cell.sellerLabel.text = [app[@"seller"] isKindOfClass:NSString.class] ? app[@"seller"] : @"";
    NSString* price = [app[@"price"] isKindOfClass:NSString.class] ? app[@"price"] : nil;
    cell.priceLabel.text = price.length > 0 ? price : MOSAICL(@"store.home.view");
    cell.iconView.image = [UIImage systemImageNamed:@"macwindow"];
    NSString* artwork = [app[@"artwork"] isKindOfClass:NSString.class] ? app[@"artwork"] : nil;
    __weak MosaicStoreAppCell* weakCell = cell;
    [self.client loadImageAtURLString:artwork completion:^(UIImage* image) {
        MosaicStoreAppCell* strongCell = weakCell;
        if (strongCell != nil && image != nil && [strongCell.representedIdentifier isEqualToString:identifier]) strongCell.iconView.image = image;
    }];
    return cell;
}

- (UICollectionReusableView*)collectionView:(UICollectionView*)collectionView viewForSupplementaryElementOfKind:(NSString*)kind atIndexPath:(NSIndexPath*)indexPath {
    MosaicStoreSectionHeaderView* header = (MosaicStoreSectionHeaderView*)[collectionView dequeueReusableSupplementaryViewOfKind:kind withReuseIdentifier:kMOSAICStoreSectionHeaderIdentifier forIndexPath:indexPath];
    if (indexPath.section >= 0 && indexPath.section < (NSInteger)self.homeSections.count) {
        NSDictionary* section = self.homeSections[(NSUInteger)indexPath.section];
        header.titleLabel.text = section[@"title"];
        header.subtitleLabel.text = section[@"subtitle"];
    }
    return header;
}

- (void)collectionView:(UICollectionView*)collectionView didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    [collectionView deselectItemAtIndexPath:indexPath animated:YES];
    NSDictionary* app = [self appAtIndexPath:indexPath];
    if (app == nil) return;
    MosaicStoreAppDetailController* detail = [[MosaicStoreAppDetailController alloc] initWithApp:app client:self.client];
    [self.navigationController pushViewController:detail animated:YES];
}

- (void)updateBackgroundState {
    if (self.modeControl.selectedSegmentIndex == 1) {
        UIContentUnavailableConfiguration* c = [UIContentUnavailableConfiguration emptyConfiguration];
        c.image = [UIImage systemImageNamed:@"person.crop.circle.badge.exclamationmark"];
        c.text = MOSAICL(@"store.home.purchases_unavailable");
        c.secondaryText = MOSAICL(@"store.home.public_catalog_purchase_note");
        self.collectionView.backgroundView = [[UIContentUnavailableView alloc] initWithConfiguration:c];
        return;
    }
    if ([self isShowingSearchResults]) {
        if (self.searchResults.count > 0) { self.collectionView.backgroundView = nil; return; }
        UIContentUnavailableConfiguration* c = self.loadingSearch ? [UIContentUnavailableConfiguration loadingConfiguration] : [UIContentUnavailableConfiguration emptyConfiguration];
        if (!self.loadingSearch) {
            c.image = [UIImage systemImageNamed:self.lastErrorMessage.length > 0 ? @"wifi.exclamationmark" : @"magnifyingglass"];
            c.text = self.lastErrorMessage.length > 0 ? MOSAICL(@"store.home.search_unavailable") : MOSAICL(@"common.no_results");
            c.secondaryText = self.lastErrorMessage.length > 0 ? self.lastErrorMessage : MOSAICL(@"store.home.try_different_query");
        }
        self.collectionView.backgroundView = [[UIContentUnavailableView alloc] initWithConfiguration:c];
        return;
    }
    if (self.homeSections.count > 0) { self.collectionView.backgroundView = nil; return; }
    UIContentUnavailableConfiguration* c = self.loadingDiscovery ? [UIContentUnavailableConfiguration loadingConfiguration] : [UIContentUnavailableConfiguration emptyConfiguration];
    if (!self.loadingDiscovery) {
        c.image = [UIImage systemImageNamed:@"bag"];
        c.text = MOSAICL(@"store.home.mac_app_store");
        c.secondaryText = self.lastErrorMessage.length > 0 ? self.lastErrorMessage : MOSAICL(@"store.home.charts_unavailable");
    }
    self.collectionView.backgroundView = [[UIContentUnavailableView alloc] initWithConfiguration:c];
}

@end
NS_ASSUME_NONNULL_END
