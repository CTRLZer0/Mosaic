/*
 * Mosaic — application library picker integration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: library presentation, document-type routing and Store navigation.
 * Changelog:
 * - 2026-08-28 — hand launch presentation to the enclosing desktop when available.
 * - 2026-08-28 — expose Desktop/Dock placement from application context menus.
 * - 2026-08-27 — broaden document-provider imports and report import progress.
 */

#import "MosaicGridController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicAppDetailSheet.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicDesktopLayoutStore.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicLogManager.h"
#import "MosaicRuntime.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsSidebarController.h"
#import "MosaicStoreController.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kSortModeKey = @"MOSAICSortMode";
static NSString* const kTapActionKey = @"MOSAICTapAction";
static NSString* const kDragReorderKey = @"MOSAICDragReorder";
static NSString* const kLongPressMenuKey = @"MOSAICLongPressMenu";
static NSString* const kEditScreenRequestNotification = @"MOSAICEditScreenRequest";

static BOOL MOSAICBoolSetting(NSString* key, BOOL defaultValue) {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    return [defaults objectForKey:key] ? [defaults boolForKey:key] : defaultValue;
}

typedef NS_ENUM(NSInteger, MOSAICTapAction) {
    MOSAICTapActionLaunch = 0,
    MOSAICTapActionDetails = 1,
};

typedef NS_ENUM(NSInteger, MOSAICCompatibilityFilter) {
    MOSAICCompatibilityFilterAll = 0,
    MOSAICCompatibilityFilterReady,
    MOSAICCompatibilityFilterPreparationRequired,
    MOSAICCompatibilityFilterExperimental,
    MOSAICCompatibilityFilterUnsupported,
};

@interface MosaicLauncherBackdropView : UIView
@property(nonatomic, strong) CAGradientLayer* depthGradient;
@property(nonatomic, strong) CAGradientLayer* highlightGradient;
@end

@implementation MosaicLauncherBackdropView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.userInteractionEnabled = NO;
    self.backgroundColor = UIColor.clearColor;

    self.depthGradient = [CAGradientLayer layer];
    self.depthGradient.locations = @[ @0.0, @0.46, @1.0 ];
    self.depthGradient.startPoint = CGPointMake(0.5, 0.0);
    self.depthGradient.endPoint = CGPointMake(0.5, 1.0);
    [self.layer addSublayer:self.depthGradient];

    self.highlightGradient = [CAGradientLayer layer];
    self.highlightGradient.locations = @[ @0.0, @0.58, @1.0 ];
    self.highlightGradient.startPoint = CGPointMake(0.0, 0.0);
    self.highlightGradient.endPoint = CGPointMake(0.78, 0.68);
    [self.layer addSublayer:self.highlightGradient];
    [self refreshGradientColors];
    (void)[self registerForTraitChanges:@[ UITraitUserInterfaceStyle.class ]
                            withAction:@selector(refreshGradientColors)];
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    self.depthGradient.frame = self.bounds;
    self.highlightGradient.frame = self.bounds;
}

- (void)refreshGradientColors {
    BOOL dark = self.traitCollection.userInterfaceStyle == UIUserInterfaceStyleDark;
    UIColor* clear = UIColor.clearColor;
    UIColor* top = [UIColor colorWithWhite:1.0 alpha:dark ? 0.045 : 0.16];
    UIColor* bottom = [UIColor colorWithWhite:0.0 alpha:dark ? 0.16 : 0.035];
    UIColor* sheen = [UIColor colorWithWhite:1.0 alpha:dark ? 0.032 : 0.10];
    self.depthGradient.colors = @[ (__bridge id)top.CGColor, (__bridge id)clear.CGColor,
                                   (__bridge id)bottom.CGColor ];
    self.highlightGradient.colors = @[ (__bridge id)sheen.CGColor, (__bridge id)clear.CGColor,
                                       (__bridge id)clear.CGColor ];
}

@end


@interface MosaicLibraryStatusPill : UIView
@property(nonatomic, strong) UIView* dotView;
@property(nonatomic, strong) UILabel* label;
- (void)updateCount:(NSUInteger)count title:(NSString*)title color:(UIColor*)color;
@end

@implementation MosaicLibraryStatusPill

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.backgroundColor = [UIColor.tertiarySystemFillColor colorWithAlphaComponent:0.52];
    MOSAICAppleApplyContinuousCorner(self.layer, 11.0);

    self.dotView = [[UIView alloc] initWithFrame:CGRectZero];
    self.dotView.translatesAutoresizingMaskIntoConstraints = NO;
    self.dotView.layer.cornerRadius = 3.5;
    [self addSubview:self.dotView];

    self.label = [[UILabel alloc] initWithFrame:CGRectZero];
    self.label.translatesAutoresizingMaskIntoConstraints = NO;
    self.label.font = [UIFont systemFontOfSize:11.5 weight:UIFontWeightMedium];
    self.label.textColor = UIColor.secondaryLabelColor;
    [self addSubview:self.label];

    [NSLayoutConstraint activateConstraints:@[
        [self.dotView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8.0],
        [self.dotView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.dotView.widthAnchor constraintEqualToConstant:7.0],
        [self.dotView.heightAnchor constraintEqualToConstant:7.0],
        [self.label.leadingAnchor constraintEqualToAnchor:self.dotView.trailingAnchor constant:5.0],
        [self.label.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-8.0],
        [self.label.topAnchor constraintEqualToAnchor:self.topAnchor constant:3.0],
        [self.label.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-3.0],
    ]];
    return self;
}

- (void)updateCount:(NSUInteger)count title:(NSString*)title color:(UIColor*)color {
    self.hidden = count == 0;
    self.dotView.backgroundColor = color;
    self.label.text = [NSString stringWithFormat:@"%lu %@", (unsigned long)count, title];
}

@end


@interface MosaicLibrarySummaryView : UIView
@property(nonatomic, strong) UILabel* countLabel;
@property(nonatomic, strong) UIStackView* statusStack;
@property(nonatomic, strong) MosaicLibraryStatusPill* readyPill;
@property(nonatomic, strong) MosaicLibraryStatusPill* preparationPill;
@property(nonatomic, strong) MosaicLibraryStatusPill* experimentalPill;
@property(nonatomic, strong) MosaicLibraryStatusPill* unsupportedPill;
@end

@implementation MosaicLibrarySummaryView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.backgroundColor = UIColor.clearColor;

    self.countLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.countLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.countLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.countLabel.textColor = UIColor.secondaryLabelColor;
    [self addSubview:self.countLabel];

    self.readyPill = [[MosaicLibraryStatusPill alloc] initWithFrame:CGRectZero];
    self.preparationPill = [[MosaicLibraryStatusPill alloc] initWithFrame:CGRectZero];
    self.experimentalPill = [[MosaicLibraryStatusPill alloc] initWithFrame:CGRectZero];
    self.unsupportedPill = [[MosaicLibraryStatusPill alloc] initWithFrame:CGRectZero];
    self.statusStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.readyPill, self.preparationPill, self.experimentalPill, self.unsupportedPill
    ]];
    self.statusStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusStack.axis = UILayoutConstraintAxisHorizontal;
    self.statusStack.alignment = UIStackViewAlignmentCenter;
    self.statusStack.spacing = 6.0;
    [self addSubview:self.statusStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.countLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:26.0],
        [self.countLabel.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.statusStack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-26.0],
        [self.statusStack.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.countLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.statusStack.leadingAnchor constant:-12.0],
    ]];
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    BOOL compact = self.bounds.size.width < 610.0;
    self.statusStack.hidden = compact;
    [self.countLabel setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                   forAxis:UILayoutConstraintAxisHorizontal];
    [self.statusStack setContentCompressionResistancePriority:compact ? UILayoutPriorityDefaultLow
                                                                     : UILayoutPriorityDefaultHigh
                                                   forAxis:UILayoutConstraintAxisHorizontal];
}

@end


#pragma mark - Grid cell

@interface MosaicGridCell : UICollectionViewCell
@property(nonatomic, strong) UIView* iconShadowView;
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UIView* statusBadgeView;
@property(nonatomic, strong) UIView* statusDotView;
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
    if (!self) return nil;
    self.separatorView = [[UIView alloc] initWithFrame:CGRectZero];
    self.separatorView.translatesAutoresizingMaskIntoConstraints = NO;
    self.separatorView.backgroundColor = [UIColor.separatorColor colorWithAlphaComponent:0.30];
    [self addSubview:self.separatorView];
    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.secondaryLabelColor;
    self.titleLabel.adjustsFontForContentSizeCategory = YES;
    [self addSubview:self.titleLabel];
    [NSLayoutConstraint activateConstraints:@[
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:9],
        [self.titleLabel.heightAnchor constraintEqualToConstant:20],
        [self.separatorView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.separatorView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.separatorView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-2],
        [self.separatorView.heightAnchor constraintEqualToConstant:0.5],
    ]];
    return self;
}

@end

@implementation MosaicGridCell

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.backgroundColor = UIColor.clearColor;
    MOSAICAppleApplyContinuousCorner(self.contentView.layer, MOSAICAppleRadiusSurface());

    UIView* selectedSurface = [[UIView alloc] initWithFrame:CGRectZero];
    selectedSurface.backgroundColor = [UIColor.tertiarySystemFillColor colorWithAlphaComponent:0.62];
    MOSAICAppleApplyContinuousCorner(selectedSurface.layer, MOSAICAppleRadiusSurface());
    self.selectedBackgroundView = selectedSurface;

    self.iconShadowView = [[UIView alloc] initWithFrame:CGRectZero];
    self.iconShadowView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconShadowView.backgroundColor = [UIColor.systemBackgroundColor colorWithAlphaComponent:0.02];
    MOSAICAppleApplyContinuousCorner(self.iconShadowView.layer, MOSAICAppleAppIconCornerRadius(76.0));
    MOSAICAppleApplyShadow(self.iconShadowView.layer, MOSAICAppleShadowElevationIcon);
    [self.contentView addSubview:self.iconShadowView];

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    MOSAICAppleApplyContinuousCorner(self.iconView.layer, MOSAICAppleAppIconCornerRadius(76.0));
    self.iconView.clipsToBounds = YES;
    self.iconView.backgroundColor = UIColor.secondarySystemBackgroundColor;
    [self.iconShadowView addSubview:self.iconView];

    self.nameLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameLabel.font = MOSAICAppleFontDesktopLabel();
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.textAlignment = NSTextAlignmentCenter;
    self.nameLabel.numberOfLines = 2;
    self.nameLabel.textColor = UIColor.labelColor;
    [self.contentView addSubview:self.nameLabel];

    self.statusBadgeView = [[UIView alloc] initWithFrame:CGRectZero];
    self.statusBadgeView.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusBadgeView.backgroundColor = [UIColor.systemBackgroundColor colorWithAlphaComponent:0.88];
    self.statusBadgeView.layer.cornerRadius = 8.5;
    self.statusBadgeView.layer.borderWidth = 0.75;
    self.statusBadgeView.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.30].CGColor;
    self.statusBadgeView.userInteractionEnabled = NO;
    [self.contentView addSubview:self.statusBadgeView];

    self.statusDotView = [[UIView alloc] initWithFrame:CGRectZero];
    self.statusDotView.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusDotView.layer.cornerRadius = 4.0;
    [self.statusBadgeView addSubview:self.statusDotView];

    self.deleteBadge = [UIButton buttonWithType:UIButtonTypeSystem];
    self.deleteBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.deleteBadge.hidden = YES;
    [self.deleteBadge setImage:[UIImage systemImageNamed:@"minus.circle.fill"]
                      forState:UIControlStateNormal];
    self.deleteBadge.tintColor = UIColor.systemRedColor;
    [self.contentView addSubview:self.deleteBadge];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconShadowView.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:6],
        [self.iconShadowView.centerXAnchor constraintEqualToAnchor:self.contentView.centerXAnchor],
        [self.iconShadowView.widthAnchor constraintEqualToConstant:76],
        [self.iconShadowView.heightAnchor constraintEqualToConstant:76],
        [self.iconView.topAnchor constraintEqualToAnchor:self.iconShadowView.topAnchor],
        [self.iconView.bottomAnchor constraintEqualToAnchor:self.iconShadowView.bottomAnchor],
        [self.iconView.leadingAnchor constraintEqualToAnchor:self.iconShadowView.leadingAnchor],
        [self.iconView.trailingAnchor constraintEqualToAnchor:self.iconShadowView.trailingAnchor],
        [self.nameLabel.topAnchor constraintEqualToAnchor:self.iconShadowView.bottomAnchor constant:7],
        [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:4],
        [self.nameLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-4],
        [self.statusBadgeView.centerXAnchor constraintEqualToAnchor:self.iconShadowView.trailingAnchor constant:-2.0],
        [self.statusBadgeView.centerYAnchor constraintEqualToAnchor:self.iconShadowView.bottomAnchor constant:-2.0],
        [self.statusBadgeView.widthAnchor constraintEqualToConstant:17.0],
        [self.statusBadgeView.heightAnchor constraintEqualToConstant:17.0],
        [self.statusDotView.centerXAnchor constraintEqualToAnchor:self.statusBadgeView.centerXAnchor],
        [self.statusDotView.centerYAnchor constraintEqualToAnchor:self.statusBadgeView.centerYAnchor],
        [self.statusDotView.widthAnchor constraintEqualToConstant:8.0],
        [self.statusDotView.heightAnchor constraintEqualToConstant:8.0],
        [self.deleteBadge.topAnchor constraintEqualToAnchor:self.iconShadowView.topAnchor constant:-6],
        [self.deleteBadge.leadingAnchor constraintEqualToAnchor:self.iconShadowView.leadingAnchor constant:-6],
        [self.deleteBadge.widthAnchor constraintEqualToConstant:26],
        [self.deleteBadge.heightAnchor constraintEqualToConstant:26],
    ]];
    return self;
}

- (void)configureCompatibilityState:(MOSAICCompatibilityState)state title:(NSString*)title {
    UIColor* color = UIColor.systemGreenColor;
    switch (state) {
        case MOSAICCompatibilityStatePreparationRequired:
            color = UIColor.systemOrangeColor;
            break;
        case MOSAICCompatibilityStateExperimental:
            color = UIColor.systemIndigoColor;
            break;
        case MOSAICCompatibilityStateUnsupported:
            color = UIColor.systemGrayColor;
            break;
        case MOSAICCompatibilityStateReady:
        default:
            color = UIColor.systemGreenColor;
            break;
    }
    self.statusDotView.backgroundColor = color;
    self.statusBadgeView.accessibilityLabel = title;
    self.statusBadgeView.isAccessibilityElement = YES;
}

- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    CGFloat scale = highlighted ? 0.965 : 1.0;
    CGFloat labelAlpha = highlighted ? 0.78 : 1.0;
    [UIView animateWithDuration:MOSAICAppleDuration(MOSAICAppleMotionDurationPress)
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:^{
        self.iconShadowView.transform = CGAffineTransformMakeScale(scale, scale);
        self.nameLabel.alpha = labelAlpha;
    } completion:nil];
}

- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    if (!selected && !self.highlighted) {
        self.iconShadowView.transform = CGAffineTransformIdentity;
        self.nameLabel.alpha = 1.0;
    }
}

- (void)setJiggling:(BOOL)jiggling {
    if (_jiggling == jiggling) return;
    _jiggling = jiggling;
    self.deleteBadge.hidden = !jiggling;
    if (jiggling) [self startWobble];
    else [self stopWobble];
}

- (void)startWobble {
    CAKeyframeAnimation* wobble = [CAKeyframeAnimation animationWithKeyPath:@"transform.rotation.z"];
    wobble.values = @[ @(-0.035), @(0.035), @(-0.035) ];
    wobble.duration = 0.22;
    wobble.repeatCount = HUGE_VALF;
    [self.iconShadowView.layer addAnimation:wobble forKey:@"mosaic.wobble"];
}

- (void)stopWobble {
    [self.iconShadowView.layer removeAnimationForKey:@"mosaic.wobble"];
}

- (void)prepareForReuse {
    [super prepareForReuse];
    self.jiggling = NO;
    [self stopWobble];
    self.entry = nil;
}

@end

#pragma mark - Library controller

@interface MosaicGridController () <
    UICollectionViewDataSource,
    UICollectionViewDelegate,
    UICollectionViewDragDelegate,
    UICollectionViewDropDelegate,
    UISearchResultsUpdating,
    UIDocumentPickerDelegate,
    MosaicAppDetailSheetDelegate>

@property(nonatomic, strong) UICollectionView* collectionView;
@property(nonatomic, strong) UIVisualEffectView* backgroundMaterialView;
@property(nonatomic, strong) MosaicLauncherBackdropView* backgroundDepthView;
@property(nonatomic, strong) UIView* backgroundTintView;
@property(nonatomic, strong) MosaicLibrarySummaryView* summaryView;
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
    self.view.backgroundColor = UIColor.clearColor;
    self.title = MOSAICL(@"desktop.customize.applications");
    self.entries = [NSMutableArray array];
    self.librarySections = @[];
    self.sortMode = (MOSAICSortMode)[NSUserDefaults.standardUserDefaults integerForKey:kSortModeKey];
    [self buildBackgroundSurface];
    [self buildSearchController];
    [self buildSummaryView];
    [self buildCollectionView];
    [self buildNavigationItems];
    [self configureNavigationAppearance];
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
    if (!self.executing) [self applySortAndReload];
}

#pragma mark - Setup

- (void)buildBackgroundSurface {
    self.backgroundMaterialView = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial]];
    self.backgroundMaterialView.translatesAutoresizingMaskIntoConstraints = NO;
    self.backgroundMaterialView.userInteractionEnabled = NO;
    [self.view addSubview:self.backgroundMaterialView];

    self.backgroundDepthView = [[MosaicLauncherBackdropView alloc] initWithFrame:CGRectZero];
    self.backgroundDepthView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.backgroundMaterialView.contentView addSubview:self.backgroundDepthView];

    self.backgroundTintView = [[UIView alloc] initWithFrame:CGRectZero];
    self.backgroundTintView.translatesAutoresizingMaskIntoConstraints = NO;
    self.backgroundTintView.userInteractionEnabled = NO;
    self.backgroundTintView.backgroundColor =
        [UIColor.secondarySystemBackgroundColor colorWithAlphaComponent:0.055];
    [self.backgroundMaterialView.contentView addSubview:self.backgroundTintView];

    [NSLayoutConstraint activateConstraints:@[
        [self.backgroundMaterialView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.backgroundMaterialView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.backgroundMaterialView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.backgroundMaterialView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.backgroundDepthView.topAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.topAnchor],
        [self.backgroundDepthView.bottomAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.bottomAnchor],
        [self.backgroundDepthView.leadingAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.leadingAnchor],
        [self.backgroundDepthView.trailingAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.trailingAnchor],
        [self.backgroundTintView.topAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.topAnchor],
        [self.backgroundTintView.bottomAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.bottomAnchor],
        [self.backgroundTintView.leadingAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.leadingAnchor],
        [self.backgroundTintView.trailingAnchor constraintEqualToAnchor:self.backgroundMaterialView.contentView.trailingAnchor],
    ]];
}

- (void)buildSummaryView {
    self.summaryView = [[MosaicLibrarySummaryView alloc] initWithFrame:CGRectZero];
    self.summaryView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.summaryView];
    [NSLayoutConstraint activateConstraints:@[
        [self.summaryView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.summaryView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.summaryView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.summaryView.heightAnchor constraintEqualToConstant:46.0],
    ]];
}

- (void)configureNavigationAppearance {
    UINavigationBar* navigationBar = self.navigationController.navigationBar;
    if (navigationBar == nil) return;

    UINavigationBarAppearance* appearance = [[UINavigationBarAppearance alloc] init];
    [appearance configureWithTransparentBackground];
    appearance.backgroundEffect = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial];
    appearance.backgroundColor = [UIColor.secondarySystemBackgroundColor colorWithAlphaComponent:0.10];
    appearance.shadowColor = [UIColor.separatorColor colorWithAlphaComponent:0.24];
    appearance.titleTextAttributes = @{
        NSForegroundColorAttributeName : UIColor.labelColor,
        NSFontAttributeName : [UIFont systemFontOfSize:17.0 weight:UIFontWeightSemibold],
    };
    navigationBar.standardAppearance = appearance;
    navigationBar.scrollEdgeAppearance = appearance;
    navigationBar.compactAppearance = appearance;
    navigationBar.tintColor = UIColor.labelColor;
}

- (void)buildSearchController {
    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.hidesNavigationBarDuringPresentation = NO;
    UISearchTextField* searchField = self.searchController.searchBar.searchTextField;
    searchField.backgroundColor = UIColor.tertiarySystemFillColor;
    searchField.textColor = UIColor.labelColor;
    searchField.leftView.tintColor = UIColor.secondaryLabelColor;
    searchField.layer.cornerCurve = kCACornerCurveContinuous;
    self.searchController.searchBar.placeholder = MOSAICL(@"settings.library.search_applications");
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
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0 / (CGFloat)columnCount]
                   heightDimension:[NSCollectionLayoutDimension fractionalHeightDimension:1.0]];
        NSCollectionLayoutItem* item = [NSCollectionLayoutItem itemWithLayoutSize:itemSize];
        NSCollectionLayoutSize* groupSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:126]];
        NSCollectionLayoutGroup* group = [NSCollectionLayoutGroup
            horizontalGroupWithLayoutSize:groupSize repeatingSubitem:item count:columnCount];
        group.interItemSpacing = [NSCollectionLayoutSpacing fixedSpacing:16];
        NSCollectionLayoutSection* layoutSection = [NSCollectionLayoutSection sectionWithGroup:group];
        layoutSection.interGroupSpacing = 12;
        layoutSection.contentInsets = NSDirectionalEdgeInsetsMake(8, 26, 28, 26);
        NSCollectionLayoutSize* headerSize = [NSCollectionLayoutSize
            sizeWithWidthDimension:[NSCollectionLayoutDimension fractionalWidthDimension:1.0]
                   heightDimension:[NSCollectionLayoutDimension absoluteDimension:42]];
        NSCollectionLayoutBoundarySupplementaryItem* header = [NSCollectionLayoutBoundarySupplementaryItem
            boundarySupplementaryItemWithLayoutSize:headerSize
                                        elementKind:UICollectionElementKindSectionHeader
                                          alignment:NSRectAlignmentTop];
        layoutSection.boundarySupplementaryItems = @[ header ];
        return layoutSection;
    }];

    self.collectionView = [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:layout];
    self.collectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionView.backgroundColor = UIColor.clearColor;
    self.collectionView.indicatorStyle = UIScrollViewIndicatorStyleDefault;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.dragDelegate = self;
    self.collectionView.dropDelegate = self;
    self.collectionView.dragInteractionEnabled = YES;
    self.collectionView.alwaysBounceVertical = YES;
    [self.collectionView registerClass:MosaicGridCell.class forCellWithReuseIdentifier:@"MosaicGridCell"];
    [self.collectionView registerClass:MosaicSectionHeaderView.class
             forSupplementaryViewOfKind:UICollectionElementKindSectionHeader
                    withReuseIdentifier:@"MosaicSectionHeader"];
    [self.view addSubview:self.collectionView];
    [NSLayoutConstraint activateConstraints:@[
        [self.collectionView.topAnchor constraintEqualToAnchor:self.summaryView.bottomAnchor],
        [self.collectionView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.collectionView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.collectionView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (void)buildNavigationItems {
    UIBarButtonItem* addButton = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemAdd target:self action:@selector(addApplicationTapped)];
    UIBarButtonItem* libraryMenuButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"line.3.horizontal.decrease"]
                style:UIBarButtonItemStylePlain target:nil action:nil];
    libraryMenuButton.menu = [self libraryMenu];
    libraryMenuButton.accessibilityLabel = MOSAICL(@"settings.library.title");
    self.navigationItem.leftBarButtonItem = libraryMenuButton;
    UIBarButtonItem* storeButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"bag"] style:UIBarButtonItemStylePlain
               target:self action:@selector(openStore)];
    storeButton.accessibilityLabel = MOSAICL(@"store.home.mac_app_store");
    UIBarButtonItem* settingsButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"gearshape"] style:UIBarButtonItemStylePlain
               target:self action:@selector(openSettings)];
    self.navigationItem.rightBarButtonItems = @[ addButton, storeButton, settingsButton ];
}

- (NSInteger)columnCountForWidth:(CGFloat)width {
    CGFloat usable = width - 48;
    NSInteger columns = (NSInteger)floor(usable / 110.0);
    return MAX(3, MIN(columns, 8));
}

#pragma mark - Sorting & data

- (NSArray<MOSAICLibraryEntry*>*)sortedApps {
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    switch (self.sortMode) {
        case MOSAICSortModeName:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                return [a.name localizedCaseInsensitiveCompare:b.name];
            }];
        case MOSAICSortModeImportDate:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                return [b.importedAt compare:a.importedAt];
            }];
        case MOSAICSortModeLastLaunch:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                if (!a.lastLaunchAt && !b.lastLaunchAt) return NSOrderedSame;
                if (!a.lastLaunchAt) return NSOrderedDescending;
                if (!b.lastLaunchAt) return NSOrderedAscending;
                return [b.lastLaunchAt compare:a.lastLaunchAt];
            }];
        case MOSAICSortModeSize:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                uint64_t sizeA = [MOSAICLibraryManager.sharedManager bundleSizeForEntry:a];
                uint64_t sizeB = [MOSAICLibraryManager.sharedManager bundleSizeForEntry:b];
                if (sizeA == sizeB) return NSOrderedSame;
                return sizeA < sizeB ? NSOrderedDescending : NSOrderedAscending;
            }];
        case MOSAICSortModeCustom:
        default:
            return [apps sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* a, MOSAICLibraryEntry* b) {
                if (a.orderIndex == b.orderIndex) return [a.importedAt compare:b.importedAt];
                return a.orderIndex < b.orderIndex ? NSOrderedAscending : NSOrderedDescending;
            }];
    }
}

- (UIMenu*)sortMenu {
    NSArray<NSNumber*>* modes = @[
        @(MOSAICSortModeCustom), @(MOSAICSortModeName), @(MOSAICSortModeImportDate),
        @(MOSAICSortModeLastLaunch), @(MOSAICSortModeSize),
    ];
    NSArray<NSString*>* titles = @[ MOSAICL(@"ui.grid_controller.sort.custom_order"), MOSAICL(@"common.name"), MOSAICL(@"ui.grid_controller.sort.import_date"),
                                     MOSAICL(@"library.detail.last_launch"), MOSAICL(@"common.size") ];
    NSMutableArray<UIAction*>* actions = [NSMutableArray array];
    [modes enumerateObjectsUsingBlock:^(NSNumber* modeNumber, NSUInteger index, BOOL* stop) {
        (void)stop;
        MOSAICSortMode mode = (MOSAICSortMode)modeNumber.integerValue;
        UIAction* action = [UIAction actionWithTitle:titles[index] image:nil identifier:nil
                                             handler:^(UIAction* selected) {
            (void)selected;
            [self setSortMode:mode];
        }];
        if (mode == self.sortMode) action.state = UIMenuElementStateOn;
        [actions addObject:action];
    }];
    return [UIMenu menuWithTitle:MOSAICL(@"ui.grid_controller.sort.menu_title") children:actions];
}

- (void)setSortMode:(MOSAICSortMode)mode {
    _sortMode = mode;
    [NSUserDefaults.standardUserDefaults setInteger:mode forKey:kSortModeKey];
    [self applySortAndReload];
    self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
}

- (NSString*)titleForCompatibilityState:(MOSAICCompatibilityState)state {
    switch (state) {
        case MOSAICCompatibilityStateReady: return MOSAICL(@"library.grid.sections.ready");
        case MOSAICCompatibilityStatePreparationRequired: return MOSAICL(@"library.grid.sections.preparation");
        case MOSAICCompatibilityStateExperimental: return MOSAICL(@"library.grid.sections.experimental");
        case MOSAICCompatibilityStateUnsupported: return MOSAICL(@"library.grid.sections.unsupported");
    }
}

- (NSString*)statusTitleForCompatibilityState:(MOSAICCompatibilityState)state {
    switch (state) {
        case MOSAICCompatibilityStateReady: return MOSAICL(@"common.ready");
        case MOSAICCompatibilityStatePreparationRequired: return MOSAICL(@"library.grid.preparation_requested");
        case MOSAICCompatibilityStateExperimental: return MOSAICL(@"library.grid.experimental");
        case MOSAICCompatibilityStateUnsupported: return MOSAICL(@"library.grid.unsupported");
    }
}

- (void)updateLibrarySummary {
    NSArray<MOSAICLibraryEntry*>* allApps = MOSAICLibraryManager.sharedManager.apps;
    NSUInteger counts[4] = { 0, 0, 0, 0 };
    for (MOSAICLibraryEntry* entry in allApps) {
        MOSAICCompatibilityState state =
            [MOSAICLibraryManager.sharedManager compatibilityStateForEntry:entry];
        if (state >= MOSAICCompatibilityStateReady && state <= MOSAICCompatibilityStateUnsupported) {
            counts[(NSUInteger)state] += 1;
        }
    }

    NSString* countKey = allApps.count == 1 ? @"settings.library.application_count.one"
                                             : @"settings.library.application_count.other";
    self.summaryView.countLabel.text = MOSAICLF(countKey, (unsigned long)allApps.count);
    [self.summaryView.readyPill updateCount:counts[MOSAICCompatibilityStateReady]
                                     title:[self statusTitleForCompatibilityState:MOSAICCompatibilityStateReady]
                                     color:UIColor.systemGreenColor];
    [self.summaryView.preparationPill updateCount:counts[MOSAICCompatibilityStatePreparationRequired]
                                           title:[self statusTitleForCompatibilityState:MOSAICCompatibilityStatePreparationRequired]
                                           color:UIColor.systemOrangeColor];
    [self.summaryView.experimentalPill updateCount:counts[MOSAICCompatibilityStateExperimental]
                                            title:[self statusTitleForCompatibilityState:MOSAICCompatibilityStateExperimental]
                                            color:UIColor.systemIndigoColor];
    [self.summaryView.unsupportedPill updateCount:counts[MOSAICCompatibilityStateUnsupported]
                                           title:[self statusTitleForCompatibilityState:MOSAICCompatibilityStateUnsupported]
                                           color:UIColor.systemGrayColor];
}

- (MOSAICCompatibilityState)stateForFilter:(MOSAICCompatibilityFilter)filter {
    switch (filter) {
        case MOSAICCompatibilityFilterReady: return MOSAICCompatibilityStateReady;
        case MOSAICCompatibilityFilterPreparationRequired: return MOSAICCompatibilityStatePreparationRequired;
        case MOSAICCompatibilityFilterExperimental: return MOSAICCompatibilityStateExperimental;
        case MOSAICCompatibilityFilterUnsupported: return MOSAICCompatibilityStateUnsupported;
        case MOSAICCompatibilityFilterAll:
        default: return MOSAICCompatibilityStateReady;
    }
}

- (UIMenu*)filterMenu {
    NSArray<NSDictionary*>* definitions = @[
        @{ @"title" : MOSAICL(@"logs.app.all"), @"filter" : @(MOSAICCompatibilityFilterAll) },
        @{ @"title" : MOSAICL(@"common.ready"), @"filter" : @(MOSAICCompatibilityFilterReady) },
        @{ @"title" : MOSAICL(@"library.grid.preparation_requested"), @"filter" : @(MOSAICCompatibilityFilterPreparationRequired) },
        @{ @"title" : MOSAICL(@"library.grid.experimental"), @"filter" : @(MOSAICCompatibilityFilterExperimental) },
        @{ @"title" : MOSAICL(@"library.grid.unsupported"), @"filter" : @(MOSAICCompatibilityFilterUnsupported) },
    ];
    NSMutableArray<UIAction*>* actions = [NSMutableArray array];
    for (NSDictionary* definition in definitions) {
        MOSAICCompatibilityFilter filter = (MOSAICCompatibilityFilter)[definition[@"filter"] integerValue];
        UIAction* action = [UIAction actionWithTitle:definition[@"title"] image:nil identifier:nil
                                             handler:^(UIAction* selected) {
            (void)selected;
            self.compatibilityFilter = filter;
            [self applySortAndReload];
            self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
        }];
        action.state = filter == self.compatibilityFilter ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    return [UIMenu menuWithTitle:MOSAICL(@"settings.compatibility.title") children:actions];
}

- (UIMenu*)libraryMenu {
    return [UIMenu menuWithTitle:MOSAICL(@"settings.library.title") children:@[ [self sortMenu], [self filterMenu] ]];
}

- (nullable MOSAICLibraryEntry*)entryAtIndexPath:(NSIndexPath*)indexPath {
    if (self.jiggleMode) {
        if (indexPath.section != 0 || indexPath.item < 0 || indexPath.item >= (NSInteger)self.entries.count) return nil;
        return self.entries[indexPath.item];
    }
    if (indexPath.section < 0 || indexPath.section >= (NSInteger)self.librarySections.count) return nil;
    NSArray<MOSAICLibraryEntry*>* sectionEntries = self.librarySections[indexPath.section][@"entries"];
    if (indexPath.item < 0 || indexPath.item >= (NSInteger)sectionEntries.count) return nil;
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
    NSMutableDictionary<NSNumber*, NSMutableArray<MOSAICLibraryEntry*>*>* grouped = [NSMutableDictionary dictionary];
    NSMutableArray<MOSAICLibraryEntry*>* visible = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in sorted) {
        MOSAICCompatibilityState state = [manager compatibilityStateForEntry:entry];
        if (self.compatibilityFilter != MOSAICCompatibilityFilterAll &&
            state != [self stateForFilter:self.compatibilityFilter]) continue;
        NSNumber* key = @(state);
        if (grouped[key] == nil) grouped[key] = [NSMutableArray array];
        [grouped[key] addObject:entry];
        [visible addObject:entry];
    }
    [self.entries removeAllObjects];
    [self.entries addObjectsFromArray:visible];
    NSMutableArray<NSDictionary*>* sections = [NSMutableArray array];
    for (NSNumber* stateNumber in @[ @(MOSAICCompatibilityStateReady),
                                      @(MOSAICCompatibilityStatePreparationRequired),
                                      @(MOSAICCompatibilityStateExperimental),
                                      @(MOSAICCompatibilityStateUnsupported) ]) {
        NSArray<MOSAICLibraryEntry*>* sectionEntries = grouped[stateNumber];
        if (sectionEntries.count == 0) continue;
        MOSAICCompatibilityState state = (MOSAICCompatibilityState)stateNumber.integerValue;
        [sections addObject:@{ @"title" : [self titleForCompatibilityState:state],
                               @"state" : stateNumber,
                               @"entries" : sectionEntries }];
    }
    self.librarySections = sections;
    [self updateLibrarySummary];
    [self.collectionView reloadData];
    [self updateEmptyState];
}

- (void)updateEmptyState {
    if (self.entries.count > 0) {
        self.collectionView.backgroundView = nil;
        return;
    }
    UIContentUnavailableConfiguration* empty = [UIContentUnavailableConfiguration emptyConfiguration];
    empty.image = [UIImage systemImageNamed:@"square.stack.3d.up.slash"];
    empty.text = MOSAICL(@"ui.grid_controller.no_apps");
    empty.secondaryText = (self.searchController.searchBar.text.length > 0 ||
                           self.compatibilityFilter != MOSAICCompatibilityFilterAll)
        ? MOSAICL(@"ui.grid_controller.empty_filtered")
        : MOSAICL(@"ui.grid_controller.empty_import_hint");
    self.collectionView.backgroundView = [[UIContentUnavailableView alloc] initWithConfiguration:empty];
}

#pragma mark - Collection view data source

- (NSInteger)collectionView:(UICollectionView*)collectionView numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    if (self.jiggleMode) return section == 0 ? (NSInteger)self.entries.count : 0;
    if (section < 0 || section >= (NSInteger)self.librarySections.count) return 0;
    return (NSInteger)[self.librarySections[section][@"entries"] count];
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    if (self.jiggleMode) return self.entries.count > 0 ? 1 : 0;
    return (NSInteger)self.librarySections.count;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicGridCell* cell = (MosaicGridCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:@"MosaicGridCell" forIndexPath:indexPath];
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    if (entry == nil) return cell;
    cell.entry = entry;
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    cell.iconView.image = [manager iconForEntry:entry];
    cell.nameLabel.text = entry.name;
    MOSAICCompatibilityState state = [manager compatibilityStateForEntry:entry];
    [cell configureCompatibilityState:state title:[self statusTitleForCompatibilityState:state]];
    [cell.deleteBadge removeTarget:nil action:NULL forControlEvents:UIControlEventAllEvents];
    [cell.deleteBadge addTarget:self action:@selector(deleteBadgeTapped:)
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
    header.titleLabel.text = self.jiggleMode ? MOSAICL(@"ui.grid_controller.custom_order")
                                             : self.librarySections[indexPath.section][@"title"];
    return header;
}

- (void)collectionView:(UICollectionView*)collectionView
       willDisplayCell:(UICollectionViewCell*)cell
    forItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    (void)indexPath;
    ((MosaicGridCell*)cell).jiggling = self.jiggleMode;
}

#pragma mark - Collection view delegate

- (void)collectionView:(UICollectionView*)collectionView didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    [collectionView deselectItemAtIndexPath:indexPath animated:YES];
    if (self.jiggleMode) return;
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    if (entry == nil) return;
    MOSAICTapAction tapAction = (MOSAICTapAction)[NSUserDefaults.standardUserDefaults integerForKey:kTapActionKey];
    if (tapAction == MOSAICTapActionDetails) [self showDetailForEntry:entry];
    else [self launchEntry:entry];
}

- (nullable UIContextMenuConfiguration*)collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath
                                         point:(CGPoint)point {
    (void)collectionView;
    (void)point;
    MOSAICLibraryEntry* entry = [self entryAtIndexPath:indexPath];
    if (self.jiggleMode || entry == nil || !MOSAICBoolSetting(kLongPressMenuKey, YES)) return nil;

    MOSAICDesktopLayoutStore* layoutStore = MOSAICDesktopLayoutStore.sharedStore;
    BOOL onDesktop = [layoutStore isEntryOnDesktop:entry];
    BOOL pinned = [layoutStore isEntryPinnedToDock:entry];

    UIAction* run = [UIAction actionWithTitle:MOSAICL(@"common.open") image:[UIImage systemImageNamed:@"play.fill"]
                                   identifier:nil handler:^(UIAction* action) {
        (void)action;
        [self launchEntry:entry];
    }];
    UIAction* details = [UIAction actionWithTitle:MOSAICL(@"common.details") image:[UIImage systemImageNamed:@"info.circle"]
                                       identifier:nil handler:^(UIAction* action) {
        (void)action;
        [self showDetailForEntry:entry];
    }];
    UIAction* desktop = [UIAction actionWithTitle:onDesktop ? MOSAICL(@"desktop.customize.remove_from_desktop") : MOSAICL(@"desktop.customize.add_to_desktop")
                                            image:[UIImage systemImageNamed:onDesktop ? @"rectangle.badge.minus" : @"rectangle.badge.plus"]
                                       identifier:nil handler:^(UIAction* action) {
        (void)action;
        [layoutStore setEntry:entry onDesktop:!onDesktop];
    }];
    UIAction* pin = [UIAction actionWithTitle:pinned ? MOSAICL(@"desktop.customize.remove_from_dock") : MOSAICL(@"desktop.customize.pin_to_dock")
                                        image:[UIImage systemImageNamed:pinned ? @"pin.slash" : @"pin"]
                                   identifier:nil handler:^(UIAction* action) {
        (void)action;
        [layoutStore setEntry:entry pinnedToDock:!pinned];
    }];
    UIAction* edit = [UIAction actionWithTitle:MOSAICL(@"ui.grid_controller.reorder_library") image:[UIImage systemImageNamed:@"arrow.up.arrow.down"]
                                    identifier:nil handler:^(UIAction* action) {
        (void)action;
        [self enterJiggleMode];
    }];
    UIAction* remove = [UIAction actionWithTitle:MOSAICL(@"common.delete") image:[UIImage systemImageNamed:@"trash"]
                                      identifier:nil handler:^(UIAction* action) {
        (void)action;
        [self confirmDeleteEntry:entry];
    }];
    remove.attributes = UIMenuElementAttributesDestructive;

    return [UIContextMenuConfiguration configurationWithIdentifier:nil previewProvider:nil
        actionProvider:^UIMenu*(NSArray<UIMenuElement*>* elements) {
        (void)elements;
        UIMenu* placement = [UIMenu menuWithTitle:MOSAICL(@"desktop.customize.placement") image:nil identifier:nil
                                          options:UIMenuOptionsDisplayInline
                                         children:@[ desktop, pin ]];
        return [UIMenu menuWithChildren:@[ run, details, placement, edit, remove ]];
    }];
}

#pragma mark - Drag & drop

- (nullable UIDragPreviewParameters*)collectionView:(UICollectionView*)collectionView
    dragPreviewParametersForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicGridCell* cell = (MosaicGridCell*)[collectionView cellForItemAtIndexPath:indexPath];
    if (![cell isKindOfClass:MosaicGridCell.class]) return nil;
    UIDragPreviewParameters* parameters = [[UIDragPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    CGRect iconFrame = [cell.contentView convertRect:cell.iconView.bounds fromView:cell.iconView];
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:iconFrame cornerRadius:22];
    return parameters;
}

- (NSArray<UIDragItem*>*)collectionView:(UICollectionView*)collectionView
    itemsForBeginningDragSession:(id<UIDragSession>)session
                 atIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    (void)session;
    if ([self entryAtIndexPath:indexPath] == nil || (!self.jiggleMode && self.librarySections.count != 1)) return @[];
    if (self.sortMode != MOSAICSortModeCustom || !MOSAICBoolSetting(kDragReorderKey, YES) ||
        self.searchController.searchBar.text.length > 0) return @[];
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
    (void)collectionView;
    (void)destinationIndexPath;
    if (!session.localDragSession || (!self.jiggleMode && self.librarySections.count != 1)) {
        return [[UICollectionViewDropProposal alloc] initWithDropOperation:UIDropOperationForbidden];
    }
    return [[UICollectionViewDropProposal alloc]
        initWithDropOperation:UIDropOperationMove intent:UICollectionViewDropIntentInsertAtDestinationIndexPath];
}

- (void)collectionView:(UICollectionView*)collectionView
       performDropWithCoordinator:(id<UICollectionViewDropCoordinator>)coordinator {
    id<UICollectionViewDropItem> dropItem = coordinator.items.firstObject;
    if (dropItem == nil) return;
    MOSAICLibraryEntry* entry = dropItem.dragItem.localObject;
    if (![entry isKindOfClass:MOSAICLibraryEntry.class]) return;
    NSUInteger sourceIndex = [self.entries indexOfObject:entry];
    if (sourceIndex == NSNotFound || coordinator.destinationIndexPath.section != 0) return;
    NSInteger target = coordinator.destinationIndexPath ? (NSInteger)coordinator.destinationIndexPath.item
                                                        : (NSInteger)sourceIndex;
    target = MAX(0, MIN(target, (NSInteger)self.entries.count));
    if ((NSInteger)sourceIndex != target) {
        [self.entries removeObjectAtIndex:sourceIndex];
        if ((NSInteger)sourceIndex < target) target -= 1;
        target = MAX(0, MIN(target, (NSInteger)self.entries.count));
        [self.entries insertObject:entry atIndex:(NSUInteger)target];
        [collectionView performBatchUpdates:^{
            [collectionView moveItemAtIndexPath:[NSIndexPath indexPathForItem:(NSInteger)sourceIndex inSection:0]
                                    toIndexPath:[NSIndexPath indexPathForItem:target inSection:0]];
        } completion:nil];
    }
    [coordinator dropItem:dropItem.dragItem
        toItemAtIndexPath:[NSIndexPath indexPathForItem:target inSection:0]];
    self.draggingEntry = nil;
    self.lastDropDestination = nil;
    [MOSAICLibraryManager.sharedManager reorderApps:self.entries];
}

- (void)collectionView:(UICollectionView*)collectionView dropSessionDidEnd:(id<UIDropSession>)session {
    (void)collectionView;
    (void)session;
    self.draggingEntry = nil;
    self.lastDropDestination = nil;
}

#pragma mark - Jiggle mode

- (void)enterJiggleMode {
    self.jiggleMode = YES;
    self.compatibilityFilter = MOSAICCompatibilityFilterAll;
    self.searchController.searchBar.text = @"";
    if (self.sortMode != MOSAICSortModeCustom) [self setSortMode:MOSAICSortModeCustom];
    else [self applySortAndReload];
    self.navigationItem.leftBarButtonItem.menu = [self libraryMenu];
    [self.collectionView reloadData];
    for (MosaicGridCell* cell in self.collectionView.visibleCells) cell.jiggling = YES;
    UIBarButtonItem* done = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:@selector(exitJiggleMode)];
    self.navigationItem.rightBarButtonItems = @[ done ];
}

- (void)exitJiggleMode {
    self.jiggleMode = NO;
    for (MosaicGridCell* cell in self.collectionView.visibleCells) cell.jiggling = NO;
    [self applySortAndReload];
    [self buildNavigationItems];
}

- (void)editScreenRequested {
    if (self.presentedViewController) {
        [self dismissViewControllerAnimated:YES completion:^{ [self enterJiggleMode]; }];
    } else {
        [self enterJiggleMode];
    }
}

- (void)deleteBadgeTapped:(UIButton*)sender {
    MosaicGridCell* cell = (MosaicGridCell*)sender.superview;
    while (cell != nil && ![cell isKindOfClass:MosaicGridCell.class]) cell = (MosaicGridCell*)cell.superview;
    MOSAICLibraryEntry* entry = [cell isKindOfClass:MosaicGridCell.class] ? cell.entry : nil;
    if (entry != nil) [self confirmDeleteEntry:entry];
}

- (void)confirmDeleteEntry:(MOSAICLibraryEntry*)entry {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"library.detail.delete_app")
                         message:MOSAICLF(@"ui.grid_controller.remove_from_library_format", entry.name)
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.delete") style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [MOSAICLibraryManager.sharedManager removeEntry:entry];
        [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
        [self applySortAndReload];
        if (self.jiggleMode && self.entries.count == 0) [self exitJiggleMode];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Detail sheet

- (void)showDetailForEntry:(MOSAICLibraryEntry*)entry {
    MosaicAppDetailSheet* sheet = [[MosaicAppDetailSheet alloc] initWithEntry:entry];
    sheet.delegate = self;
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:sheet];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    if (navigation.sheetPresentationController) {
        navigation.sheetPresentationController.detents = @[
            UISheetPresentationControllerDetent.mediumDetent,
            UISheetPresentationControllerDetent.largeDetent,
        ];
        navigation.sheetPresentationController.prefersGrabberVisible = YES;
    }
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didRequestRun:(MOSAICLibraryEntry*)entry {
    (void)sheet;
    [self dismissViewControllerAnimated:YES completion:^{ [self launchEntry:entry]; }];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didRequestDelete:(MOSAICLibraryEntry*)entry {
    (void)sheet;
    [MOSAICLibraryManager.sharedManager removeEntry:entry];
    [MOSAICDesktopLayoutStore.sharedStore pruneMissingEntries];
    [self dismissViewControllerAnimated:YES completion:^{ [self applySortAndReload]; }];
}

- (void)detailSheet:(MosaicAppDetailSheet*)sheet didFinishAOTBuild:(MOSAICLibraryEntry*)entry {
    (void)sheet;
    (void)entry;
    [self applySortAndReload];
}

#pragma mark - Launch

- (nullable MOSAICLibraryEntry*)automationEntryForBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.bundleIdentifier isEqualToString:bundleIdentifier]) return entry;
    }
    return nil;
}

- (void)recordAutomationFailure:(NSString*)message bundleIdentifier:(NSString*)bundleIdentifier {
    NSString* logID = [MOSAICLogManager.sharedManager
        beginSessionForApp:bundleIdentifier.length > 0 ? bundleIdentifier : @"Mosaic automation"
                 appVersion:nil bundleIdentifier:bundleIdentifier];
    [MOSAICLogManager.sharedManager appendLine:message toSession:logID];
    [MOSAICLogManager.sharedManager endSession:logID outcome:@"Automazione non riuscita"];
}

- (void)launchAutomationEntry:(MOSAICLibraryEntry*)entry bundleIdentifier:(NSString*)bundleIdentifier {
    if (entry == nil) {
        [self recordAutomationFailure:[NSString stringWithFormat:@"[MosaicAutomation] bundle non trovato: %@",
             bundleIdentifier ?: @"(vuoto)"] bundleIdentifier:bundleIdentifier];
        return;
    }
    [self applySortAndReload];
    [self launchEntry:entry];
}

- (void)runAutomationForBundleIdentifier:(NSString* _Nullable)bundleIdentifier
                              importPath:(NSString* _Nullable)importPath {
    if (importPath.length == 0) {
        [self launchAutomationEntry:[self automationEntryForBundleIdentifier:bundleIdentifier]
                   bundleIdentifier:bundleIdentifier];
        return;
    }
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* sourceURL = [importPath hasPrefix:@"/"] ? [NSURL fileURLWithPath:importPath]
        : [documents URLByAppendingPathComponent:importPath];
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported = [manager importBundlesAtURLs:@[ sourceURL ]
                                                                       errors:&errors progress:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self applySortAndReload];
            MOSAICLibraryEntry* entry = [self automationEntryForBundleIdentifier:bundleIdentifier];
            if (entry == nil && bundleIdentifier.length == 0) entry = imported.firstObject;
            if (entry == nil) {
                NSString* details = errors.firstObject.localizedDescription ?:
                    [NSString stringWithFormat:@"importazione completata senza un bundle avviabile: %@", sourceURL.path];
                [self recordAutomationFailure:[NSString stringWithFormat:@"[MosaicAutomation] %@", details]
                              bundleIdentifier:bundleIdentifier];
                return;
            }
            [self launchAutomationEntry:entry bundleIdentifier:bundleIdentifier];
        });
    });
}

- (void)launchEntry:(MOSAICLibraryEntry*)entry {
    id<MosaicGridControllerLaunchDelegate> delegate = self.launchDelegate;
    if (delegate != nil && [delegate gridController:self didRequestLaunchEntry:entry]) {
        return;
    }
    if (self.executing || self.launchPreparationInFlight) return;
    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
    NSString* bundlePath = bundleURL.path;
    self.launchPreparationInFlight = YES;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* planError = nil;
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &planError);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.launchPreparationInFlight = NO;
            if (plan == nil) {
                UIAlertController* failed = [UIAlertController
                    alertControllerWithTitle:MOSAICL(@"ui.grid_controller.launch_analysis_failed")
                                     message:planError.localizedDescription ?: MOSAICL(@"ui.grid_controller.could_not_analyze_bundle")
                              preferredStyle:UIAlertControllerStyleAlert];
                [failed addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
                [self presentViewController:failed animated:YES completion:nil];
                return;
            }
            NSDictionary* analysis = plan[@"analysis"];
            if (![analysis[@"architectureSupported"] boolValue]) {
                NSString* reason = analysis[@"reason"] ?:
                    @"Questa app non contiene una slice ARM64/ARM64e eseguibile su iPad.";
                UIAlertController* unsupported = [UIAlertController
                    alertControllerWithTitle:MOSAICL(@"ui.grid_controller.unsupported_app") message:reason
                              preferredStyle:UIAlertControllerStyleAlert];
                [unsupported addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
                [self presentViewController:unsupported animated:YES completion:nil];
                return;
            }
            if (![plan[@"available"] boolValue] && ![plan[@"requiresPreparation"] boolValue]) {
                NSString* reason = plan[@"rationale"] ?: @"Nessun provider di esecuzione è disponibile su questo dispositivo.";
                UIAlertController* unavailable = [UIAlertController
                    alertControllerWithTitle:MOSAICL(@"ui.grid_controller.launch_unavailable") message:reason
                              preferredStyle:UIAlertControllerStyleAlert];
                [unavailable addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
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
    if (![plan[@"provider"] isEqualToString:@"AOT"]) {
        UIAlertController* unavailable = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.grid_controller.unsupported_provider")
                             message:MOSAICL(@"ui.grid_controller.the_current_ios_runner_executes_applications_u")
                      preferredStyle:UIAlertControllerStyleAlert];
        [unavailable addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
        [self presentViewController:unavailable animated:YES completion:nil];
        return;
    }

    const BOOL nativeMobileRuntime = [plan[@"nativeMobileRuntime"] boolValue];
    if (!nativeMobileRuntime &&
        ([plan[@"requiresPreparation"] boolValue] ||
         ![MOSAICLibraryManager.sharedManager isAOTReady:entry])) {
        NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
        BOOL automaticAOT = [defaults objectForKey:@"MOSAICAutomaticAOT"]
            ? [defaults boolForKey:@"MOSAICAutomaticAOT"] : YES;
        if (!automaticAOT) {
            UIAlertController* disabled = [UIAlertController
                alertControllerWithTitle:MOSAICL(@"ui.grid_controller.automatic_preparation_disabled")
                                 message:MOSAICL(@"ui.grid_controller.enable_automatic_aot_preparation_in_execution_")
                          preferredStyle:UIAlertControllerStyleAlert];
            [disabled addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
            [self presentViewController:disabled animated:YES completion:nil];
            return;
        }
        UIAlertController* preparing = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.grid_controller.automatic_preparation")
                             message:MOSAICL(@"ui.grid_controller.mosaic_is_preparing_the_aot_image_you_can_keep")
                      preferredStyle:UIAlertControllerStyleAlert];
        UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
            initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
        spinner.translatesAutoresizingMaskIntoConstraints = NO;
        [preparing.view addSubview:spinner];
        [spinner.centerXAnchor constraintEqualToAnchor:preparing.view.centerXAnchor].active = YES;
        [spinner.bottomAnchor constraintEqualToAnchor:preparing.view.bottomAnchor constant:-18].active = YES;
        [spinner startAnimating];
        __block BOOL cancelled = NO;
        [preparing addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel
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
                    if (cancelled) return;
                    if (!prepared) {
                        UIAlertController* failed = [UIAlertController
                            alertControllerWithTitle:MOSAICL(@"ui.grid_controller.preparation_failed")
                                             message:error.localizedDescription ?: MOSAICL(@"ui.grid_controller.could_not_prepare_app")
                                      preferredStyle:UIAlertControllerStyleAlert];
                        [failed addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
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
    MosaicGuestConsoleController* console = [[MosaicGuestConsoleController alloc]
        initWithBundlePath:bundleURL.path appName:entry.name appVersion:entry.version
          bundleIdentifier:entry.bundleIdentifier];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:console];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    navigation.navigationBar.barStyle = UIBarStyleBlack;
    __weak __typeof__(self) weakSelf = self;
    console.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) return;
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
    title.text = MOSAICL(@"ui.grid_controller.importing");
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.textAlignment = NSTextAlignmentCenter;
    [panel addSubview:title];
    UILabel* status = [[UILabel alloc] initWithFrame:CGRectZero];
    status.translatesAutoresizingMaskIntoConstraints = NO;
    status.text = MOSAICL(@"ui.grid_controller.analyzing_and_extracting");
    status.textColor = UIColor.secondaryLabelColor;
    status.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    status.textAlignment = NSTextAlignmentCenter;
    status.numberOfLines = 0;
    [panel addSubview:status];
    UIProgressView* progressView = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
    progressView.translatesAutoresizingMaskIntoConstraints = NO;
    progressView.progress = 0.0;
    [panel addSubview:progressView];
    UILabel* percentage = [[UILabel alloc] initWithFrame:CGRectZero];
    percentage.translatesAutoresizingMaskIntoConstraints = NO;
    percentage.text = @"0%";
    percentage.font = [UIFont monospacedDigitSystemFontOfSize:17.0 weight:UIFontWeightSemibold];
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
    if (totalItems == 0 || self.importProgressView == nil) return;
    double current = MIN(1.0, MAX(0.0, currentItemFraction));
    double fraction = MIN(1.0, MAX(0.0, ((double)completedItems + current) / (double)totalItems));
    self.importProgressView.progress = (float)fraction;
    int percentage = (int)(fraction * 100.0 + 0.5);
    if (completedItems < totalItems) percentage = MIN(percentage, 99);
    self.importProgressLabel.text = [NSString stringWithFormat:@"%d%%", percentage];
    if (completedItems < totalItems) {
        self.importProgressStatusLabel.text = totalItems == 1 ? MOSAICL(@"ui.grid_controller.analyzing_and_extracting")
            : MOSAICLF(@"ui.grid_controller.item_progress_format",
                (unsigned long)(completedItems + 1), (unsigned long)totalItems);
    } else {
        self.importProgressStatusLabel.text = MOSAICL(@"ui.grid_controller.import_complete");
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
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:@[ UTTypeItem ]];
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
    if (urls.count == 0) return;
    [self showImportProgressForTotalItems:urls.count];
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported = [MOSAICLibraryManager.sharedManager
            importBundlesAtURLs:urls errors:&errors
            progress:^(NSUInteger completedItems, NSUInteger totalItems, double currentItemFraction) {
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong __typeof__(weakSelf) progressSelf = weakSelf;
                if (progressSelf != nil) {
                    [progressSelf updateImportProgressCompletedItems:completedItems
                                                         totalItems:totalItems
                                                currentItemFraction:currentItemFraction];
                }
            });
        }];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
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
            alertControllerWithTitle:MOSAICL(@"ui.grid_controller.import_complete")
                             message:[NSString stringWithFormat:MOSAICLocalizedPluralString(@"ui.grid_controller.apps_imported", imported.count),
                                 (unsigned long)imported.count]
                      preferredStyle:UIAlertControllerStyleAlert];
        [success addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
        [self presentViewController:success animated:YES completion:nil];
        return;
    }
    NSMutableString* detail = [NSMutableString string];
    if (imported.count > 0) {
        [detail appendFormat:MOSAICLocalizedPluralString(@"ui.grid_controller.imported_apps", imported.count), (unsigned long)imported.count];
        [detail appendString:@"\n"];
    }
    for (NSError* error in errors) [detail appendFormat:@"• %@\n", error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error")];
    if (detail.length == 0) [detail appendString:MOSAICL(@"ui.grid_controller.could_not_import_selected_items")];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:imported.count > 0 ? MOSAICL(@"ui.grid_controller.partial_import") : MOSAICL(@"settings.core.import_failed")
                         message:detail preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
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
    [self.navigationController pushViewController:[[MosaicStoreController alloc] init] animated:YES];
}

#pragma mark - Settings

- (void)openSettings {
    id<MosaicGridControllerLaunchDelegate> delegate = self.launchDelegate;
    if ([delegate respondsToSelector:@selector(gridControllerDidRequestSettings:)] &&
        [delegate gridControllerDidRequestSettings:self]) {
        return;
    }

    // Standalone Library fallback: use the same fixed-column Settings shell as
    // the desktop system window rather than reconstructing the legacy split view.
    MosaicSettingsWindowController* settings = [[MosaicSettingsWindowController alloc] init];
    settings.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:settings animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
