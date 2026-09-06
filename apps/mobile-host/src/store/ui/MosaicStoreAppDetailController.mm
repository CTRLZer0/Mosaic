/*
 * Mosaic — Mac App Store app detail screen.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Rich detail presentation for a public Mac App Store application.
 * Changelog:
 *   2026-08-27: Initial detail screen with screenshots and reviews.
 *   2026-08-27: Stable coordinated loading, expandable copy, tappable screenshots,
 *               prominent acquisition, sharing and in-app Safari presentation.
 */
#import "MosaicStoreAppDetailController.h"

#import <SafariServices/SafariServices.h>

#import "MosaicStoreClient.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

#pragma mark - Expandable copy

@interface MosaicExpandableTextView : UIControl
@property(nonatomic, strong) UILabel* textLabel;
@property(nonatomic, strong) UIButton* toggleButton;
@property(nonatomic, assign) BOOL expanded;
@end

@implementation MosaicExpandableTextView

- (instancetype)initWithText:(NSString*)text collapsedLines:(NSInteger)collapsedLines {
    self = [super initWithFrame:CGRectZero];
    if (!self) return nil;

    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentFill;
    stack.spacing = 6;
    [self addSubview:stack];

    self.textLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.textLabel.adjustsFontForContentSizeCategory = YES;
    self.textLabel.numberOfLines = collapsedLines;
    self.textLabel.text = text;
    [stack addArrangedSubview:self.textLabel];

    self.toggleButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.toggleButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeading;
    self.toggleButton.titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    [self.toggleButton setTitle:MOSAICL(@"store.detail.other") forState:UIControlStateNormal];
    [self.toggleButton addTarget:self action:@selector(toggleExpanded) forControlEvents:UIControlEventTouchUpInside];
    [stack addArrangedSubview:self.toggleButton];

    [self addTarget:self action:@selector(toggleExpanded) forControlEvents:UIControlEventTouchUpInside];
    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:self.topAnchor],
        [stack.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [stack.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
    ]];
    return self;
}

- (void)toggleExpanded {
    self.expanded = !self.expanded;
    self.textLabel.numberOfLines = self.expanded ? 0 : 5;
    [self.toggleButton setTitle:self.expanded ? MOSAICL(@"store.detail.less") : MOSAICL(@"store.detail.other") forState:UIControlStateNormal];
    [UIView animateWithDuration:0.2 animations:^{
        [self.superview layoutIfNeeded];
    }];
}

@end

#pragma mark - Full-screen screenshot viewer

@interface MosaicStoreScreenshotViewerController : UIViewController <UIScrollViewDelegate>
@property(nonatomic, copy) NSArray<NSString*>* urls;
@property(nonatomic, strong) MosaicStoreClient* client;
@property(nonatomic, assign) NSInteger initialIndex;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, strong) UIPageControl* pageControl;
@property(nonatomic, assign) BOOL positionedInitialPage;
@end

@implementation MosaicStoreScreenshotViewerController

- (instancetype)initWithURLs:(NSArray<NSString*>*)urls
                      client:(MosaicStoreClient*)client
                       index:(NSInteger)index {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) return nil;
    _urls = [urls copy];
    _client = client;
    _initialIndex = MAX(0, MIN(index, (NSInteger)urls.count - 1));
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.navigationController.navigationBar.barStyle = UIBarStyleBlack;
    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemClose
                             target:self
                             action:@selector(closeViewer)];

    self.scrollView = [[UIScrollView alloc] initWithFrame:CGRectZero];
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.scrollView.pagingEnabled = YES;
    self.scrollView.showsHorizontalScrollIndicator = NO;
    self.scrollView.delegate = self;
    self.scrollView.backgroundColor = UIColor.blackColor;
    [self.view addSubview:self.scrollView];

    UIStackView* pages = [[UIStackView alloc] initWithFrame:CGRectZero];
    pages.translatesAutoresizingMaskIntoConstraints = NO;
    pages.axis = UILayoutConstraintAxisHorizontal;
    pages.spacing = 0;
    [self.scrollView addSubview:pages];

    self.pageControl = [[UIPageControl alloc] initWithFrame:CGRectZero];
    self.pageControl.translatesAutoresizingMaskIntoConstraints = NO;
    self.pageControl.numberOfPages = self.urls.count;
    self.pageControl.currentPage = self.initialIndex;
    self.pageControl.userInteractionEnabled = NO;
    [self.view addSubview:self.pageControl];

    [NSLayoutConstraint activateConstraints:@[
        [self.scrollView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.scrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:self.pageControl.topAnchor constant:-8],
        [pages.leadingAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.leadingAnchor],
        [pages.trailingAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.trailingAnchor],
        [pages.topAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.topAnchor],
        [pages.bottomAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.bottomAnchor],
        [pages.heightAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.heightAnchor],
        [self.pageControl.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.pageControl.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-10],
    ]];

    for (NSString* url in self.urls) {
        UIImageView* imageView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"photo"]];
        imageView.translatesAutoresizingMaskIntoConstraints = NO;
        imageView.contentMode = UIViewContentModeScaleAspectFit;
        imageView.backgroundColor = UIColor.blackColor;
        [pages addArrangedSubview:imageView];
        [NSLayoutConstraint activateConstraints:@[
            [imageView.widthAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.widthAnchor],
            [imageView.heightAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.heightAnchor],
        ]];
        __weak UIImageView* weakImageView = imageView;
        [self.client loadImageAtURLString:url completion:^(UIImage* image) {
            if (image != nil) weakImageView.image = image;
        }];
    }
    [self updateViewerTitle];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    if (!self.positionedInitialPage && self.scrollView.bounds.size.width > 0) {
        self.positionedInitialPage = YES;
        [self.scrollView setContentOffset:CGPointMake(self.initialIndex * self.scrollView.bounds.size.width, 0)
                                animated:NO];
    }
}

- (void)scrollViewDidScroll:(UIScrollView*)scrollView {
    if (scrollView.bounds.size.width <= 0) return;
    NSInteger page = (NSInteger)llround(scrollView.contentOffset.x / scrollView.bounds.size.width);
    self.pageControl.currentPage = MAX(0, MIN(page, self.urls.count - 1));
    [self updateViewerTitle];
}

- (void)updateViewerTitle {
    self.title = MOSAICLF(@"store.detail.viewer_position_format",
        (long)(self.pageControl.currentPage + 1), (unsigned long)self.urls.count);
}

- (void)closeViewer { [self dismissViewControllerAnimated:YES completion:nil]; }
@end

#pragma mark - Detail controller

@interface MosaicStoreAppDetailController ()
@property(nonatomic, copy) NSDictionary<NSString*, id>* app;
@property(nonatomic, copy, nullable) NSDictionary<NSString*, id>* details;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* reviews;
@property(nonatomic, strong) MosaicStoreClient* client;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, strong) UIStackView* contentStack;
@property(nonatomic, copy, nullable) NSString* loadError;
@end

@implementation MosaicStoreAppDetailController

- (instancetype)initWithApp:(NSDictionary<NSString*, id>*)app client:(MosaicStoreClient*)client {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) return nil;
    _app = [app copy];
    _client = client;
    _reviews = @[];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = @"";
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    [self buildScrollView];
    [self renderContent];
    [self loadFullDetails];
}

- (void)buildScrollView {
    self.scrollView = [[UIScrollView alloc] initWithFrame:CGRectZero];
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.scrollView.alwaysBounceVertical = YES;
    [self.view addSubview:self.scrollView];

    self.contentStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.contentStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.contentStack.axis = UILayoutConstraintAxisVertical;
    self.contentStack.alignment = UIStackViewAlignmentFill;
    self.contentStack.spacing = 18;
    [self.scrollView addSubview:self.contentStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.scrollView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.scrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.contentStack.topAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.topAnchor constant:20],
        [self.contentStack.leadingAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.leadingAnchor constant:24],
        [self.contentStack.trailingAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.trailingAnchor constant:-24],
        [self.contentStack.bottomAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.bottomAnchor constant:-36],
    ]];
}

- (void)loadFullDetails {
    NSNumber* adamID = [self.app[@"adamID"] isKindOfClass:NSNumber.class] ? self.app[@"adamID"] : nil;
    if (adamID == nil) return;

    dispatch_group_t group = dispatch_group_create();
    __block NSError* detailsError = nil;
    __weak __typeof__(self) weakSelf = self;

    dispatch_group_enter(group);
    [self.client lookupAppWithID:adamID completion:^(NSDictionary<NSString*,id>* app, NSError* error) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) {
            self.details = app;
            detailsError = error;
        }
        dispatch_group_leave(group);
    }];

    dispatch_group_enter(group);
    [self.client fetchReviewsForAppID:adamID completion:^(NSArray<NSDictionary<NSString*,id>*>* reviews, NSError* error) {
        (void)error;
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) self.reviews = reviews ?: @[];
        dispatch_group_leave(group);
    }];

    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        self.loadError = detailsError.localizedDescription;
        [self renderContent];
    });
}

- (NSDictionary<NSString*, id>*)mergedApp {
    NSMutableDictionary* merged = [self.app mutableCopy];
    if (self.details != nil) [merged addEntriesFromDictionary:self.details];
    return merged;
}

- (void)renderContent {
    for (UIView* view in self.contentStack.arrangedSubviews.copy) {
        [self.contentStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }

    NSDictionary* app = [self mergedApp];
    [self.contentStack addArrangedSubview:[self headerViewForApp:app]];
    [self.contentStack addArrangedSubview:[self ratingSummaryForApp:app]];

    NSArray<NSString*>* screenshots = [self screenshotURLsForApp:app];
    if (screenshots.count > 0) {
        [self addSectionTitle:MOSAICL(@"store.detail.preview")];
        [self.contentStack addArrangedSubview:[self screenshotsView:screenshots]];
    }

    NSString* descriptionText = [self stringForKey:@"description" inDictionary:app];
    if (descriptionText.length > 0) {
        [self addSectionTitle:MOSAICL(@"store.detail.description")];
        [self.contentStack addArrangedSubview:[[MosaicExpandableTextView alloc] initWithText:descriptionText collapsedLines:5]];
    }

    NSString* releaseNotes = [self stringForKey:@"releaseNotes" inDictionary:app];
    if (releaseNotes.length > 0) {
        [self addSectionTitle:MOSAICL(@"store.detail.whats_new")];
        [self.contentStack addArrangedSubview:[[MosaicExpandableTextView alloc] initWithText:releaseNotes collapsedLines:4]];
    }

    if (self.reviews.count > 0) {
        [self addSectionTitle:MOSAICL(@"store.detail.recent_reviews")];
        for (NSDictionary* review in self.reviews) [self.contentStack addArrangedSubview:[self reviewView:review]];
    }

    [self addSectionTitle:MOSAICL(@"store.detail.information")];
    [self.contentStack addArrangedSubview:[self informationViewForApp:app]];

    if (self.loadError.length > 0) {
        UILabel* error = [self bodyLabel:MOSAICLF(@"store.detail.some_details_unavailable_format", self.loadError)];
        error.textColor = UIColor.secondaryLabelColor;
        [self.contentStack addArrangedSubview:error];
    }
}

- (UIView*)headerViewForApp:(NSDictionary<NSString*, id>*)app {
    UIStackView* header = [[UIStackView alloc] initWithFrame:CGRectZero];
    header.axis = UILayoutConstraintAxisHorizontal;
    header.alignment = UIStackViewAlignmentTop;
    header.spacing = 18;

    UIImageView* icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"macwindow"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.contentMode = UIViewContentModeScaleAspectFill;
    icon.clipsToBounds = YES;
    icon.layer.cornerRadius = 25;
    icon.layer.cornerCurve = kCACornerCurveContinuous;
    icon.backgroundColor = UIColor.secondarySystemBackgroundColor;
    [NSLayoutConstraint activateConstraints:@[
        [icon.widthAnchor constraintEqualToConstant:124],
        [icon.heightAnchor constraintEqualToConstant:124],
    ]];
    [header addArrangedSubview:icon];

    UIStackView* text = [[UIStackView alloc] initWithFrame:CGRectZero];
    text.axis = UILayoutConstraintAxisVertical;
    text.alignment = UIStackViewAlignmentLeading;
    text.spacing = 6;
    [header addArrangedSubview:text];

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    title.adjustsFontForContentSizeCategory = YES;
    title.numberOfLines = 2;
    title.text = [self stringForKey:@"name" inDictionary:app] ?: MOSAICL(@"common.application");
    [text addArrangedSubview:title];

    UILabel* seller = [[UILabel alloc] initWithFrame:CGRectZero];
    seller.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    seller.textColor = UIColor.secondaryLabelColor;
    seller.numberOfLines = 2;
    seller.text = [self stringForKey:@"seller" inDictionary:app] ?: @"";
    [text addArrangedSubview:seller];

    UIButton* acquire = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* acquireConfig = [UIButtonConfiguration filledButtonConfiguration];
    NSString* price = [self stringForKey:@"price" inDictionary:app];
    NSString* lowercasePrice = price.lowercaseString;
    acquireConfig.title = (price.length == 0 || [lowercasePrice isEqualToString:@"free"] || [lowercasePrice isEqualToString:@"gratis"])
        ? MOSAICL(@"store.detail.get") : price;
    acquireConfig.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    acquire.configuration = acquireConfig;
    [acquire addTarget:self action:@selector(acquisitionTapped) forControlEvents:UIControlEventTouchUpInside];
    [text addArrangedSubview:acquire];

    UIView* spacer = [[UIView alloc] initWithFrame:CGRectZero];
    [text addArrangedSubview:spacer];

    UIStackView* utilities = [[UIStackView alloc] initWithFrame:CGRectZero];
    utilities.axis = UILayoutConstraintAxisHorizontal;
    utilities.spacing = 8;
    utilities.alignment = UIStackViewAlignmentTop;

    UIButton* share = [self roundIconButton:@"square.and.arrow.up" accessibility:MOSAICL(@"store.detail.share_app")];
    [share addTarget:self action:@selector(shareTapped:) forControlEvents:UIControlEventTouchUpInside];
    [utilities addArrangedSubview:share];

    UIButton* safari = [self roundIconButton:@"safari" accessibility:MOSAICL(@"store.detail.open_in_browser")];
    NSString* urlString = [self stringForKey:@"url" inDictionary:app];
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    safari.enabled = [url.scheme.lowercaseString isEqualToString:@"https"];
    [safari addTarget:self action:@selector(openInSafariTapped:) forControlEvents:UIControlEventTouchUpInside];
    [utilities addArrangedSubview:safari];
    [header addArrangedSubview:utilities];

    NSString* artworkURL = [self stringForKey:@"artworkLarge" inDictionary:app] ?: [self stringForKey:@"artwork" inDictionary:app];
    __weak UIImageView* weakIcon = icon;
    [self.client loadImageAtURLString:artworkURL completion:^(UIImage* image) {
        if (image != nil) weakIcon.image = image;
    }];
    return header;
}

- (UIButton*)roundIconButton:(NSString*)symbol accessibility:(NSString*)label {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* config = [UIButtonConfiguration tintedButtonConfiguration];
    config.image = [UIImage systemImageNamed:symbol];
    config.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    button.configuration = config;
    button.accessibilityLabel = label;
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:44],
        [button.heightAnchor constraintEqualToConstant:44],
    ]];
    return button;
}

- (UIView*)ratingSummaryForApp:(NSDictionary<NSString*, id>*)app {
    UIStackView* strip = [[UIStackView alloc] initWithFrame:CGRectZero];
    strip.axis = UILayoutConstraintAxisHorizontal;
    strip.distribution = UIStackViewDistributionFillEqually;
    strip.alignment = UIStackViewAlignmentFill;
    strip.spacing = 0;
    strip.layoutMargins = UIEdgeInsetsMake(14, 0, 14, 0);
    strip.layoutMarginsRelativeArrangement = YES;

    NSNumber* rating = [app[@"rating"] isKindOfClass:NSNumber.class] ? app[@"rating"] : nil;
    NSNumber* count = [app[@"ratingCount"] isKindOfClass:NSNumber.class] ? app[@"ratingCount"] : nil;
    NSString* ratingValue = rating != nil ? [NSString stringWithFormat:@"%.1f", rating.doubleValue] : @"—";
    NSString* stars = rating != nil ? [self starsForRating:rating.doubleValue] : MOSAICL(@"store.detail.no_ratings");
    NSString* ratingSubtitle = count.longLongValue > 0
        ? MOSAICLF(@"store.detail.ratings_format", [self compactNumber:count]) : stars;
    [strip addArrangedSubview:[self metricViewWithValue:ratingValue title:rating != nil ? stars : MOSAICL(@"store.detail.ratings") subtitle:ratingSubtitle]];

    NSString* contentRating = [self stringForKey:@"contentRating" inDictionary:app] ?: @"—";
    [strip addArrangedSubview:[self metricViewWithValue:contentRating title:MOSAICL(@"store.detail.age") subtitle:MOSAICL(@"store.detail.rating")]];

    NSString* genre = [self stringForKey:@"genre" inDictionary:app] ?: @"—";
    [strip addArrangedSubview:[self metricViewWithValue:genre title:MOSAICL(@"store.detail.category") subtitle:MOSAICL(@"store.detail.mac_app_store")]];
    return strip;
}

- (UIView*)metricViewWithValue:(NSString*)value title:(NSString*)title subtitle:(NSString*)subtitle {
    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 3;
    UILabel* valueLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    valueLabel.font = [UIFont systemFontOfSize:25 weight:UIFontWeightSemibold];
    valueLabel.textColor = UIColor.secondaryLabelColor;
    valueLabel.textAlignment = NSTextAlignmentCenter;
    valueLabel.numberOfLines = 1;
    valueLabel.adjustsFontSizeToFitWidth = YES;
    valueLabel.minimumScaleFactor = 0.7;
    valueLabel.text = value;
    [stack addArrangedSubview:valueLabel];
    UILabel* titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    titleLabel.textColor = UIColor.secondaryLabelColor;
    titleLabel.textAlignment = NSTextAlignmentCenter;
    titleLabel.text = title;
    [stack addArrangedSubview:titleLabel];
    UILabel* subtitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    subtitleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption2];
    subtitleLabel.textColor = UIColor.tertiaryLabelColor;
    subtitleLabel.textAlignment = NSTextAlignmentCenter;
    subtitleLabel.text = subtitle;
    [stack addArrangedSubview:subtitleLabel];
    return stack;
}

- (NSArray<NSString*>*)screenshotURLsForApp:(NSDictionary<NSString*, id>*)app {
    NSMutableOrderedSet* urls = [NSMutableOrderedSet orderedSet];
    for (NSString* key in @[@"screenshotUrls", @"ipadScreenshotUrls"]) {
        id raw = app[key];
        if (![raw isKindOfClass:NSArray.class]) continue;
        for (id candidate in raw) {
            if ([candidate isKindOfClass:NSString.class] && [candidate hasPrefix:@"https://"]) [urls addObject:candidate];
            if (urls.count >= 10) break;
        }
        if (urls.count >= 10) break;
    }
    return urls.array;
}

- (UIView*)screenshotsView:(NSArray<NSString*>*)urls {
    UIScrollView* scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.showsHorizontalScrollIndicator = NO;
    scroll.alwaysBounceHorizontal = YES;
    scroll.decelerationRate = UIScrollViewDecelerationRateFast;

    UIStackView* row = [[UIStackView alloc] initWithFrame:CGRectZero];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    row.axis = UILayoutConstraintAxisHorizontal;
    row.alignment = UIStackViewAlignmentFill;
    row.spacing = 14;
    [scroll addSubview:row];

    [NSLayoutConstraint activateConstraints:@[
        [scroll.heightAnchor constraintEqualToConstant:350],
        [row.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor],
        [row.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor],
        [row.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor],
        [row.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor],
        [row.heightAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
    ]];

    CGFloat widthMultiplier = UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPad ? 0.62 : 0.86;
    [urls enumerateObjectsUsingBlock:^(NSString* url, NSUInteger index, BOOL* stop) {
        (void)stop;
        UIControl* card = [[UIControl alloc] initWithFrame:CGRectZero];
        card.translatesAutoresizingMaskIntoConstraints = NO;
        card.tag = (NSInteger)index;
        card.backgroundColor = UIColor.secondarySystemBackgroundColor;
        card.layer.cornerRadius = 16;
        card.layer.cornerCurve = kCACornerCurveContinuous;
        card.layer.masksToBounds = YES;
        [card addTarget:self action:@selector(screenshotTapped:) forControlEvents:UIControlEventTouchUpInside];
        [row addArrangedSubview:card];
        [NSLayoutConstraint activateConstraints:@[
            [card.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor multiplier:widthMultiplier],
            [card.heightAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
        ]];

        UIImageView* imageView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"photo"]];
        imageView.translatesAutoresizingMaskIntoConstraints = NO;
        imageView.contentMode = UIViewContentModeScaleAspectFit;
        imageView.backgroundColor = UIColor.secondarySystemBackgroundColor;
        imageView.userInteractionEnabled = NO;
        [card addSubview:imageView];
        [NSLayoutConstraint activateConstraints:@[
            [imageView.topAnchor constraintEqualToAnchor:card.topAnchor],
            [imageView.leadingAnchor constraintEqualToAnchor:card.leadingAnchor],
            [imageView.trailingAnchor constraintEqualToAnchor:card.trailingAnchor],
            [imageView.bottomAnchor constraintEqualToAnchor:card.bottomAnchor],
        ]];
        __weak UIImageView* weakImageView = imageView;
        [self.client loadImageAtURLString:url completion:^(UIImage* image) {
            if (image != nil) weakImageView.image = image;
        }];
    }];
    return scroll;
}

- (void)screenshotTapped:(UIControl*)sender {
    NSArray* urls = [self screenshotURLsForApp:[self mergedApp]];
    if (sender.tag < 0 || sender.tag >= (NSInteger)urls.count) return;
    MosaicStoreScreenshotViewerController* viewer = [[MosaicStoreScreenshotViewerController alloc]
        initWithURLs:urls client:self.client index:sender.tag];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:viewer];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)addSectionTitle:(NSString*)text {
    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle3];
    title.adjustsFontForContentSizeCategory = YES;
    title.text = text;
    [self.contentStack addArrangedSubview:title];
}

- (UILabel*)bodyLabel:(NSString*)text {
    UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
    label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    label.adjustsFontForContentSizeCategory = YES;
    label.numberOfLines = 0;
    label.text = text;
    return label;
}

- (UIView*)reviewView:(NSDictionary<NSString*, id>*)review {
    UIStackView* card = [[UIStackView alloc] initWithFrame:CGRectZero];
    card.axis = UILayoutConstraintAxisVertical;
    card.alignment = UIStackViewAlignmentFill;
    card.spacing = 5;
    card.layoutMargins = UIEdgeInsetsMake(14, 14, 14, 14);
    card.layoutMarginsRelativeArrangement = YES;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;

    NSInteger rating = [review[@"rating"] isKindOfClass:NSNumber.class] ? [review[@"rating"] integerValue] : 0;
    NSString* titleText = [self stringForKey:@"title" inDictionary:review] ?: MOSAICL(@"store.detail.review");
    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.numberOfLines = 2;
    title.text = [NSString stringWithFormat:@"%@  %@", [self starsForRating:rating], titleText];
    [card addArrangedSubview:title];

    NSString* author = [self stringForKey:@"author" inDictionary:review];
    if (author.length > 0) {
        UILabel* byline = [[UILabel alloc] initWithFrame:CGRectZero];
        byline.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
        byline.textColor = UIColor.secondaryLabelColor;
        byline.text = author;
        [card addArrangedSubview:byline];
    }
    [card addArrangedSubview:[self bodyLabel:[self stringForKey:@"content" inDictionary:review] ?: @""]];
    return card;
}

- (UIView*)informationViewForApp:(NSDictionary<NSString*, id>*)app {
    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentFill;
    stack.spacing = 0;
    NSMutableArray<NSArray<NSString*>*>* rows = [NSMutableArray array];
    [self appendRow:MOSAICL(@"store.detail.developer") value:[self stringForKey:@"seller" inDictionary:app] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.version") value:[self stringForKey:@"version" inDictionary:app] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.category") value:[self stringForKey:@"genre" inDictionary:app] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.minimum_macos") value:[self stringForKey:@"minimumOS" inDictionary:app] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.rating") value:[self stringForKey:@"contentRating" inDictionary:app] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.size") value:[self formattedSize:[self stringForKey:@"fileSizeBytes" inDictionary:app]] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.languages") value:[self joinedArray:app[@"languageCodesISO2A"]] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.advisories") value:[self joinedArray:app[@"advisories"]] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.updated") value:[self formattedDate:[self stringForKey:@"currentVersionReleaseDate" inDictionary:app]] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.initial_release") value:[self formattedDate:[self stringForKey:@"releaseDate" inDictionary:app]] toRows:rows];
    [self appendRow:MOSAICL(@"store.detail.bundle_id") value:[self stringForKey:@"bundleID" inDictionary:app] toRows:rows];
    NSNumber* adamID = [app[@"adamID"] isKindOfClass:NSNumber.class] ? app[@"adamID"] : nil;
    [self appendRow:MOSAICL(@"store.detail.apple_id") value:adamID.stringValue toRows:rows];

    [rows enumerateObjectsUsingBlock:^(NSArray<NSString*>* row, NSUInteger index, BOOL* stop) {
        (void)stop;
        UIStackView* line = [[UIStackView alloc] initWithFrame:CGRectZero];
        line.axis = UILayoutConstraintAxisHorizontal;
        line.alignment = UIStackViewAlignmentTop;
        line.spacing = 16;
        line.layoutMargins = UIEdgeInsetsMake(11, 0, 11, 0);
        line.layoutMarginsRelativeArrangement = YES;
        UILabel* key = [[UILabel alloc] initWithFrame:CGRectZero];
        key.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
        key.textColor = UIColor.secondaryLabelColor;
        key.text = row[0];
        [key.widthAnchor constraintEqualToConstant:140].active = YES;
        [line addArrangedSubview:key];
        UILabel* value = [[UILabel alloc] initWithFrame:CGRectZero];
        value.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
        value.textAlignment = NSTextAlignmentRight;
        value.numberOfLines = 0;
        value.text = row[1];
        [line addArrangedSubview:value];
        [stack addArrangedSubview:line];
        if (index + 1 < rows.count) {
            UIView* separator = [[UIView alloc] initWithFrame:CGRectZero];
            separator.backgroundColor = UIColor.separatorColor;
            [separator.heightAnchor constraintEqualToConstant:0.5].active = YES;
            [stack addArrangedSubview:separator];
        }
    }];
    return stack;
}

- (void)acquisitionTapped {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"store.detail.download_in_mosaic")
        message:MOSAICL(@"store.detail.this_is_the_only_acquisition_button_it_will_co")
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)shareTapped:(UIButton*)sender {
    NSDictionary* app = [self mergedApp];
    NSString* urlString = [self stringForKey:@"url" inDictionary:app];
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    NSString* name = [self stringForKey:@"name" inDictionary:app] ?: MOSAICL(@"store.detail.app");
    NSMutableArray* items = [NSMutableArray arrayWithObject:name];
    if (url != nil) [items addObject:url];
    UIActivityViewController* activity = [[UIActivityViewController alloc] initWithActivityItems:items applicationActivities:nil];
    activity.popoverPresentationController.sourceView = sender;
    activity.popoverPresentationController.sourceRect = sender.bounds;
    [self presentViewController:activity animated:YES completion:nil];
}

- (void)openInSafariTapped:(UIButton*)sender {
    (void)sender;
    NSString* urlString = [self stringForKey:@"url" inDictionary:[self mergedApp]];
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if (url == nil || ![url.scheme.lowercaseString isEqualToString:@"https"]) return;
    SFSafariViewController* safari = [[SFSafariViewController alloc] initWithURL:url];
    safari.modalPresentationStyle = UIModalPresentationPageSheet;
    [self presentViewController:safari animated:YES completion:nil];
}

- (nullable NSString*)stringForKey:(NSString*)key inDictionary:(NSDictionary*)dictionary {
    id value = dictionary[key];
    return [value isKindOfClass:NSString.class] && [(NSString*)value length] > 0 ? value : nil;
}

- (void)appendRow:(NSString*)title value:(nullable NSString*)value toRows:(NSMutableArray<NSArray<NSString*>*>*)rows {
    if (value.length > 0) [rows addObject:@[title, value]];
}

- (nullable NSString*)joinedArray:(id)raw {
    if (![raw isKindOfClass:NSArray.class]) return nil;
    NSMutableArray* values = [NSMutableArray array];
    for (id item in raw) if ([item isKindOfClass:NSString.class] && [item length] > 0) [values addObject:item];
    return values.count > 0 ? [values componentsJoinedByString:@", "] : nil;
}

- (nullable NSString*)formattedSize:(nullable NSString*)bytesString {
    long long bytes = bytesString.longLongValue;
    if (bytes <= 0) return nil;
    return [NSByteCountFormatter stringFromByteCount:bytes countStyle:NSByteCountFormatterCountStyleFile];
}

- (nullable NSString*)formattedDate:(nullable NSString*)isoDate {
    if (isoDate.length == 0) return nil;
    NSISO8601DateFormatter* parser = [[NSISO8601DateFormatter alloc] init];
    NSDate* date = [parser dateFromString:isoDate];
    if (date == nil) return isoDate;
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateStyle = NSDateFormatterMediumStyle;
    formatter.timeStyle = NSDateFormatterNoStyle;
    return [formatter stringFromDate:date];
}

- (NSString*)compactNumber:(NSNumber*)number {
    NSNumberFormatter* formatter = [[NSNumberFormatter alloc] init];
    formatter.numberStyle = NSNumberFormatterDecimalStyle;
    formatter.maximumFractionDigits = 0;
    return [formatter stringFromNumber:number] ?: number.stringValue;
}

- (NSString*)starsForRating:(double)rating {
    NSInteger rounded = MAX(0, MIN(5, (NSInteger)llround(rating)));
    NSMutableString* stars = [NSMutableString string];
    for (NSInteger index = 0; index < 5; ++index) [stars appendString:index < rounded ? @"★" : @"☆"];
    return stars;
}

@end
NS_ASSUME_NONNULL_END
