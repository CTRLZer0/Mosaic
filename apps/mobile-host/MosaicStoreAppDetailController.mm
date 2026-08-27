/*
 * Mosaic — Mac App Store app detail screen.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Rich detail presentation for a public Mac App Store application.
 * Changelog: 2026-08-27 — initial detail screen with screenshots and reviews.
 */
#import "MosaicStoreAppDetailController.h"

#import "MosaicStoreClient.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStoreAppDetailController ()
@property(nonatomic, copy) NSDictionary<NSString*, id>* app;
@property(nonatomic, copy, nullable) NSDictionary<NSString*, id>* details;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* reviews;
@property(nonatomic, strong) MosaicStoreClient* client;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, strong) UIStackView* contentStack;
@property(nonatomic, strong) UIActivityIndicatorView* loadingIndicator;
@property(nonatomic, copy, nullable) NSString* loadError;
@end

@implementation MosaicStoreAppDetailController

- (instancetype)initWithApp:(NSDictionary<NSString*, id>*)app
                      client:(MosaicStoreClient*)client {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) {
        return nil;
    }
    _app = [app copy];
    _client = client;
    _reviews = @[];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = [self stringForKey:@"name" inDictionary:self.app] ?: @"App";
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;

    [self buildScrollView];
    [self renderContent];
    [self loadFullDetails];
}

#pragma mark - Setup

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
        [self.contentStack.topAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.topAnchor constant:24],
        [self.contentStack.leadingAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.leadingAnchor constant:24],
        [self.contentStack.trailingAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.trailingAnchor constant:-24],
        [self.contentStack.bottomAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.bottomAnchor constant:-36],
    ]];
}

#pragma mark - Data

- (void)loadFullDetails {
    NSNumber* adamID = [self.app[@"adamID"] isKindOfClass:NSNumber.class]
        ? self.app[@"adamID"] : nil;
    if (adamID == nil) {
        return;
    }

    self.loadingIndicator = [[UIActivityIndicatorView alloc]
        initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    [self.loadingIndicator startAnimating];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithCustomView:self.loadingIndicator];

    __weak __typeof__(self) weakSelf = self;
    [self.client lookupAppWithID:adamID completion:^(NSDictionary<NSString*,id>* app,
                                                     NSError* error) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        [strongSelf.loadingIndicator stopAnimating];
        strongSelf.navigationItem.rightBarButtonItem = nil;
        strongSelf.details = app;
        strongSelf.loadError = error.localizedDescription;
        [strongSelf renderContent];
    }];

    [self.client fetchReviewsForAppID:adamID
                           completion:^(NSArray<NSDictionary<NSString*,id>*>* reviews,
                                        NSError* error) {
        (void)error;
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        strongSelf.reviews = reviews;
        [strongSelf renderContent];
    }];
}

- (NSDictionary<NSString*, id>*)mergedApp {
    NSMutableDictionary<NSString*, id>* merged = [self.app mutableCopy];
    if (self.details != nil) {
        [merged addEntriesFromDictionary:self.details];
    }
    return merged;
}

#pragma mark - Rendering

- (void)renderContent {
    for (UIView* view in self.contentStack.arrangedSubviews.copy) {
        [self.contentStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }

    NSDictionary<NSString*, id>* app = [self mergedApp];
    [self.contentStack addArrangedSubview:[self headerViewForApp:app]];

    NSArray<NSString*>* screenshots = [self screenshotURLsForApp:app];
    if (screenshots.count > 0) {
        [self addSectionTitle:@"Anteprima"];
        [self.contentStack addArrangedSubview:[self screenshotsView:screenshots]];
    }

    NSString* descriptionText = [self stringForKey:@"description" inDictionary:app];
    if (descriptionText.length > 0) {
        [self addSectionTitle:@"Descrizione"];
        [self.contentStack addArrangedSubview:[self bodyLabel:descriptionText]];
    }

    NSString* releaseNotes = [self stringForKey:@"releaseNotes" inDictionary:app];
    if (releaseNotes.length > 0) {
        [self addSectionTitle:@"Novità"];
        [self.contentStack addArrangedSubview:[self bodyLabel:releaseNotes]];
    }

    if (self.reviews.count > 0) {
        [self addSectionTitle:@"Recensioni recenti"];
        for (NSDictionary<NSString*, id>* review in self.reviews) {
            [self.contentStack addArrangedSubview:[self reviewView:review]];
        }
    }

    [self addSectionTitle:@"Informazioni"];
    [self.contentStack addArrangedSubview:[self informationViewForApp:app]];

    if (self.loadError.length > 0) {
        UILabel* error = [self bodyLabel:[NSString stringWithFormat:
            @"Alcuni dettagli non sono disponibili: %@", self.loadError]];
        error.textColor = UIColor.secondaryLabelColor;
        [self.contentStack addArrangedSubview:error];
    }

    [self.contentStack addArrangedSubview:[self actionsViewForApp:app]];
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
    icon.layer.cornerRadius = 24;
    icon.layer.cornerCurve = kCACornerCurveContinuous;
    icon.backgroundColor = UIColor.secondarySystemBackgroundColor;
    [NSLayoutConstraint activateConstraints:@[
        [icon.widthAnchor constraintEqualToConstant:120],
        [icon.heightAnchor constraintEqualToConstant:120],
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
    title.text = [self stringForKey:@"name" inDictionary:app] ?: @"App";
    [text addArrangedSubview:title];

    UILabel* seller = [[UILabel alloc] initWithFrame:CGRectZero];
    seller.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    seller.textColor = UIColor.secondaryLabelColor;
    seller.numberOfLines = 2;
    seller.text = [self stringForKey:@"seller" inDictionary:app] ?: @"";
    [text addArrangedSubview:seller];

    NSMutableArray<NSString*>* facts = [NSMutableArray array];
    NSNumber* rating = [app[@"rating"] isKindOfClass:NSNumber.class] ? app[@"rating"] : nil;
    NSNumber* count = [app[@"ratingCount"] isKindOfClass:NSNumber.class] ? app[@"ratingCount"] : nil;
    if (rating != nil) {
        NSString* ratingText = [NSString stringWithFormat:@"%.1f ★", rating.doubleValue];
        if (count != nil) {
            ratingText = [ratingText stringByAppendingFormat:@"  %@ valutazioni",
                [self compactNumber:count]];
        }
        [facts addObject:ratingText];
    }
    NSString* genre = [self stringForKey:@"genre" inDictionary:app];
    if (genre.length > 0) [facts addObject:genre];
    NSString* contentRating = [self stringForKey:@"contentRating" inDictionary:app];
    if (contentRating.length > 0) [facts addObject:contentRating];

    UILabel* metadata = [[UILabel alloc] initWithFrame:CGRectZero];
    metadata.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    metadata.textColor = UIColor.secondaryLabelColor;
    metadata.numberOfLines = 2;
    metadata.text = [facts componentsJoinedByString:@"  •  "];
    [text addArrangedSubview:metadata];

    UIButton* download = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* config = [UIButtonConfiguration filledButtonConfiguration];
    NSString* price = [self stringForKey:@"price" inDictionary:app];
    config.title = price.length > 0 ? price : @"Download";
    config.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    download.configuration = config;
    download.enabled = NO;
    download.accessibilityHint = @"Il download richiede un provider Apple autenticato.";
    [text addArrangedSubview:download];

    NSString* artworkURL = [self stringForKey:@"artworkLarge" inDictionary:app]
        ?: [self stringForKey:@"artwork" inDictionary:app];
    __weak UIImageView* weakIcon = icon;
    [self.client loadImageAtURLString:artworkURL completion:^(UIImage* image) {
        if (image != nil) weakIcon.image = image;
    }];
    return header;
}

- (NSArray<NSString*>*)screenshotURLsForApp:(NSDictionary<NSString*, id>*)app {
    NSMutableOrderedSet<NSString*>* urls = [NSMutableOrderedSet orderedSet];
    for (NSString* key in @[ @"screenshotUrls", @"ipadScreenshotUrls" ]) {
        id raw = app[key];
        if (![raw isKindOfClass:NSArray.class]) continue;
        for (id candidate in (NSArray*)raw) {
            if ([candidate isKindOfClass:NSString.class] &&
                [(NSString*)candidate hasPrefix:@"https://"]) {
                [urls addObject:candidate];
            }
            if (urls.count >= 8) break;
        }
        if (urls.count >= 8) break;
    }
    return urls.array;
}

- (UIView*)screenshotsView:(NSArray<NSString*>*)urls {
    UIScrollView* scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.showsHorizontalScrollIndicator = NO;
    scroll.alwaysBounceHorizontal = YES;

    UIStackView* row = [[UIStackView alloc] initWithFrame:CGRectZero];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    row.axis = UILayoutConstraintAxisHorizontal;
    row.alignment = UIStackViewAlignmentFill;
    row.spacing = 12;
    [scroll addSubview:row];

    [NSLayoutConstraint activateConstraints:@[
        [scroll.heightAnchor constraintEqualToConstant:320],
        [row.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor],
        [row.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor],
        [row.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor],
        [row.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor],
        [row.heightAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
    ]];

    for (NSString* url in urls) {
        UIImageView* screenshot = [[UIImageView alloc] initWithFrame:CGRectZero];
        screenshot.translatesAutoresizingMaskIntoConstraints = NO;
        screenshot.contentMode = UIViewContentModeScaleAspectFit;
        screenshot.clipsToBounds = YES;
        screenshot.layer.cornerRadius = 14;
        screenshot.layer.cornerCurve = kCACornerCurveContinuous;
        screenshot.backgroundColor = UIColor.secondarySystemBackgroundColor;
        screenshot.image = [UIImage systemImageNamed:@"photo"];
        [NSLayoutConstraint activateConstraints:@[
            [screenshot.widthAnchor constraintEqualToConstant:500],
        ]];
        [row addArrangedSubview:screenshot];
        __weak UIImageView* weakScreenshot = screenshot;
        [self.client loadImageAtURLString:url completion:^(UIImage* image) {
            if (image != nil) weakScreenshot.image = image;
        }];
    }
    return scroll;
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

    NSInteger rating = [review[@"rating"] isKindOfClass:NSNumber.class]
        ? [review[@"rating"] integerValue] : 0;
    NSMutableString* stars = [NSMutableString string];
    for (NSInteger i = 0; i < 5; ++i) [stars appendString:i < rating ? @"★" : @"☆"];
    NSString* titleText = [self stringForKey:@"title" inDictionary:review] ?: @"Recensione";
    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.numberOfLines = 2;
    title.text = [NSString stringWithFormat:@"%@  %@", stars, titleText];
    [card addArrangedSubview:title];

    NSString* author = [self stringForKey:@"author" inDictionary:review];
    if (author.length > 0) {
        UILabel* byline = [[UILabel alloc] initWithFrame:CGRectZero];
        byline.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
        byline.textColor = UIColor.secondaryLabelColor;
        byline.text = author;
        [card addArrangedSubview:byline];
    }

    UILabel* content = [self bodyLabel:[self stringForKey:@"content" inDictionary:review] ?: @""];
    [card addArrangedSubview:content];
    return card;
}

- (UIView*)informationViewForApp:(NSDictionary<NSString*, id>*)app {
    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentFill;
    stack.spacing = 0;

    NSMutableArray<NSArray<NSString*>*>* rows = [NSMutableArray array];
    [self appendRow:@"Sviluppatore" value:[self stringForKey:@"seller" inDictionary:app] toRows:rows];
    [self appendRow:@"Versione" value:[self stringForKey:@"version" inDictionary:app] toRows:rows];
    [self appendRow:@"Categoria" value:[self stringForKey:@"genre" inDictionary:app] toRows:rows];
    [self appendRow:@"macOS minimo" value:[self stringForKey:@"minimumOS" inDictionary:app] toRows:rows];
    [self appendRow:@"Classificazione" value:[self stringForKey:@"contentRating" inDictionary:app] toRows:rows];
    [self appendRow:@"Dimensione" value:[self formattedSize:[self stringForKey:@"fileSizeBytes" inDictionary:app]] toRows:rows];
    [self appendRow:@"Lingue" value:[self joinedArray:app[@"languageCodesISO2A"]] toRows:rows];
    [self appendRow:@"Avvertenze" value:[self joinedArray:app[@"advisories"]] toRows:rows];
    [self appendRow:@"Aggiornata" value:[self formattedDate:[self stringForKey:@"currentVersionReleaseDate" inDictionary:app]] toRows:rows];
    [self appendRow:@"Prima uscita" value:[self formattedDate:[self stringForKey:@"releaseDate" inDictionary:app]] toRows:rows];
    [self appendRow:@"Bundle ID" value:[self stringForKey:@"bundleID" inDictionary:app] toRows:rows];
    NSNumber* adamID = [app[@"adamID"] isKindOfClass:NSNumber.class] ? app[@"adamID"] : nil;
    [self appendRow:@"Apple ID" value:adamID.stringValue toRows:rows];

    for (NSUInteger index = 0; index < rows.count; ++index) {
        NSArray<NSString*>* row = rows[index];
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
    }
    return stack;
}

- (UIView*)actionsViewForApp:(NSDictionary<NSString*, id>*)app {
    UIStackView* actions = [[UIStackView alloc] initWithFrame:CGRectZero];
    actions.axis = UILayoutConstraintAxisHorizontal;
    actions.alignment = UIStackViewAlignmentFill;
    actions.distribution = UIStackViewDistributionFillEqually;
    actions.spacing = 12;

    UIButton* apple = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* appleConfig = [UIButtonConfiguration tintedButtonConfiguration];
    appleConfig.title = @"Apri su App Store";
    appleConfig.image = [UIImage systemImageNamed:@"arrow.up.right.square"];
    appleConfig.imagePadding = 7;
    apple.configuration = appleConfig;
    NSString* urlString = [self stringForKey:@"url" inDictionary:app];
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    apple.enabled = [url.scheme.lowercaseString isEqualToString:@"https"];
    [apple addAction:[UIAction actionWithHandler:^(UIAction* action) {
        (void)action;
        if (url != nil) {
            [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
        }
    }] forControlEvents:UIControlEventTouchUpInside];
    [actions addArrangedSubview:apple];

    UIButton* download = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* downloadConfig = [UIButtonConfiguration filledButtonConfiguration];
    downloadConfig.title = @"Download in Mosaic";
    downloadConfig.image = [UIImage systemImageNamed:@"arrow.down.circle"];
    downloadConfig.imagePadding = 7;
    download.configuration = downloadConfig;
    download.enabled = NO;
    [actions addArrangedSubview:download];
    return actions;
}

#pragma mark - Formatting

- (nullable NSString*)stringForKey:(NSString*)key inDictionary:(NSDictionary*)dictionary {
    id value = dictionary[key];
    return [value isKindOfClass:NSString.class] && [(NSString*)value length] > 0
        ? (NSString*)value : nil;
}

- (void)appendRow:(NSString*)title
             value:(nullable NSString*)value
            toRows:(NSMutableArray<NSArray<NSString*>*>*)rows {
    if (value.length > 0) [rows addObject:@[ title, value ]];
}

- (nullable NSString*)joinedArray:(id)raw {
    if (![raw isKindOfClass:NSArray.class]) return nil;
    NSMutableArray<NSString*>* values = [NSMutableArray array];
    for (id item in (NSArray*)raw) {
        if ([item isKindOfClass:NSString.class] && [(NSString*)item length] > 0) {
            [values addObject:item];
        }
    }
    return values.count > 0 ? [values componentsJoinedByString:@", "] : nil;
}

- (nullable NSString*)formattedSize:(nullable NSString*)bytesString {
    long long bytes = bytesString.longLongValue;
    if (bytes <= 0) return nil;
    return [NSByteCountFormatter stringFromByteCount:bytes
                                         countStyle:NSByteCountFormatterCountStyleFile];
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

@end

NS_ASSUME_NONNULL_END
