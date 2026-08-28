/*
 * Mosaic — desktop application dock.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: material-backed dock layout, application buttons and state markers.
 * Changelog:
 * - 2026-08-28: bound dock capacity by orientation for landscape iPads.
 * - 2026-08-28: make repeated edge changes constraint-safe.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopDockView.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kDockButtonEntryIDPrefix = @"dev.mosaic.dock.app.";
static const CGFloat kDockIconSize = 52.0;
static const NSInteger kMaximumVerticalDockApplications = 6;
static const NSInteger kMaximumHorizontalDockApplications = 8;

@interface MosaicDockApplicationButton : UIControl
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UIView* indicatorView;
@property(nonatomic, strong) UIView* suspendedBadge;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* entry;
@property(nonatomic, assign) MOSAICDockApplicationState applicationState;
@end

@implementation MosaicDockApplicationButton

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.accessibilityTraits = UIAccessibilityTraitButton;

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.clipsToBounds = YES;
    self.iconView.layer.cornerRadius = 13.0;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconView.backgroundColor = UIColor.secondarySystemBackgroundColor;
    [self addSubview:self.iconView];

    self.indicatorView = [[UIView alloc] initWithFrame:CGRectZero];
    self.indicatorView.translatesAutoresizingMaskIntoConstraints = NO;
    self.indicatorView.layer.cornerRadius = 2.5;
    self.indicatorView.backgroundColor = UIColor.labelColor;
    self.indicatorView.hidden = YES;
    [self addSubview:self.indicatorView];

    self.suspendedBadge = [[UIView alloc] initWithFrame:CGRectZero];
    self.suspendedBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.suspendedBadge.layer.cornerRadius = 5.0;
    self.suspendedBadge.backgroundColor = UIColor.systemOrangeColor;
    self.suspendedBadge.hidden = YES;
    [self addSubview:self.suspendedBadge];

    [NSLayoutConstraint activateConstraints:@[
        [self.widthAnchor constraintEqualToConstant:64.0],
        [self.heightAnchor constraintEqualToConstant:64.0],
        [self.iconView.centerXAnchor constraintEqualToAnchor:self.centerXAnchor],
        [self.iconView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor constant:-2.0],
        [self.iconView.widthAnchor constraintEqualToConstant:kDockIconSize],
        [self.iconView.heightAnchor constraintEqualToConstant:kDockIconSize],
        [self.indicatorView.widthAnchor constraintEqualToConstant:5.0],
        [self.indicatorView.heightAnchor constraintEqualToConstant:5.0],
        [self.indicatorView.centerXAnchor constraintEqualToAnchor:self.centerXAnchor],
        [self.indicatorView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-1.0],
        [self.suspendedBadge.widthAnchor constraintEqualToConstant:10.0],
        [self.suspendedBadge.heightAnchor constraintEqualToConstant:10.0],
        [self.suspendedBadge.trailingAnchor constraintEqualToAnchor:self.iconView.trailingAnchor constant:2.0],
        [self.suspendedBadge.topAnchor constraintEqualToAnchor:self.iconView.topAnchor constant:-2.0],
    ]];
    return self;
}

- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    self.transform = highlighted ? CGAffineTransformMakeScale(0.92, 0.92)
                                 : CGAffineTransformIdentity;
    self.alpha = highlighted ? 0.78 : 1.0;
}

- (void)setApplicationState:(MOSAICDockApplicationState)applicationState {
    _applicationState = applicationState;
    self.indicatorView.hidden = applicationState == MOSAICDockApplicationStateIdle;
    self.suspendedBadge.hidden = applicationState != MOSAICDockApplicationStateSuspended;
    self.iconView.alpha = applicationState == MOSAICDockApplicationStateSuspended ? 0.62 : 1.0;
    self.indicatorView.backgroundColor =
        applicationState == MOSAICDockApplicationStateMinimized
            ? UIColor.secondaryLabelColor : UIColor.labelColor;
}

@end

@interface MosaicDesktopDockView ()
@property(nonatomic, strong) UIVisualEffectView* materialView;
@property(nonatomic, strong) UIStackView* stackView;
@property(nonatomic, strong) UIView* separatorView;
@property(nonatomic, strong) UIButton* libraryButton;
@property(nonatomic, strong) UIButton* settingsButton;
@property(nonatomic, strong) UIButton* edgeButton;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* states;
@property(nonatomic, strong, nullable) NSLayoutConstraint* separatorWidthConstraint;
@property(nonatomic, strong, nullable) NSLayoutConstraint* separatorHeightConstraint;
@end

@implementation MosaicDesktopDockView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.states = [NSMutableDictionary dictionary];
    self.layer.cornerRadius = 24.0;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.layer.shadowColor = UIColor.blackColor.CGColor;
    self.layer.shadowOpacity = 0.22;
    self.layer.shadowRadius = 24.0;
    self.layer.shadowOffset = CGSizeMake(0.0, 10.0);

    UIBlurEffect* effect = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
    self.materialView = [[UIVisualEffectView alloc] initWithEffect:effect];
    self.materialView.translatesAutoresizingMaskIntoConstraints = NO;
    self.materialView.layer.cornerRadius = 24.0;
    self.materialView.layer.cornerCurve = kCACornerCurveContinuous;
    self.materialView.clipsToBounds = YES;
    [self addSubview:self.materialView];

    self.stackView = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.stackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.stackView.alignment = UIStackViewAlignmentCenter;
    self.stackView.spacing = 4.0;
    [self.materialView.contentView addSubview:self.stackView];

    self.libraryButton = [self chromeButtonWithImage:@"square.grid.2x2.fill"
                                        accessibility:@"Libreria applicazioni"
                                               action:@selector(libraryTapped)];
    self.settingsButton = [self chromeButtonWithImage:@"gearshape.fill"
                                         accessibility:@"Impostazioni Mosaic"
                                                action:@selector(settingsTapped)];
    self.edgeButton = [self chromeButtonWithImage:@"arrow.left.and.right"
                                      accessibility:@"Sposta dock"
                                             action:@selector(edgeTapped)];

    self.separatorView = [[UIView alloc] initWithFrame:CGRectZero];
    self.separatorView.translatesAutoresizingMaskIntoConstraints = NO;
    self.separatorView.backgroundColor = UIColor.separatorColor;

    [NSLayoutConstraint activateConstraints:@[
        [self.materialView.topAnchor constraintEqualToAnchor:self.topAnchor],
        [self.materialView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [self.materialView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [self.materialView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [self.stackView.topAnchor constraintEqualToAnchor:self.materialView.contentView.topAnchor constant:8.0],
        [self.stackView.bottomAnchor constraintEqualToAnchor:self.materialView.contentView.bottomAnchor constant:-8.0],
        [self.stackView.leadingAnchor constraintEqualToAnchor:self.materialView.contentView.leadingAnchor constant:8.0],
        [self.stackView.trailingAnchor constraintEqualToAnchor:self.materialView.contentView.trailingAnchor constant:-8.0],
    ]];

    _edge = MOSAICDesktopAppearance.sharedAppearance.dockEdge;
    self.stackView.axis = _edge == MOSAICDockEdgeBottom
        ? UILayoutConstraintAxisHorizontal : UILayoutConstraintAxisVertical;
    [self reloadApplications];
    return self;
}

- (UIButton*)chromeButtonWithImage:(NSString*)imageName
                     accessibility:(NSString*)accessibility
                            action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:imageName];
    configuration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    configuration.baseForegroundColor = UIColor.labelColor;
    button.configuration = configuration;
    button.accessibilityLabel = accessibility;
    [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:52.0],
        [button.heightAnchor constraintEqualToConstant:52.0],
    ]];
    return button;
}

- (void)setEdge:(MOSAICDockEdge)edge {
    if (_edge == edge) return;
    _edge = edge;
    self.stackView.axis = edge == MOSAICDockEdgeBottom
        ? UILayoutConstraintAxisHorizontal : UILayoutConstraintAxisVertical;
    [self reloadApplications];
}

- (NSArray<MOSAICLibraryEntry*>*)dockEntries {
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    NSArray<MOSAICLibraryEntry*>* sorted = [apps sortedArrayUsingComparator:^NSComparisonResult(
        MOSAICLibraryEntry* left, MOSAICLibraryEntry* right) {
        if (left.lastLaunchAt != nil || right.lastLaunchAt != nil) {
            if (left.lastLaunchAt == nil) return NSOrderedDescending;
            if (right.lastLaunchAt == nil) return NSOrderedAscending;
            NSComparisonResult dateOrder = [right.lastLaunchAt compare:left.lastLaunchAt];
            if (dateOrder != NSOrderedSame) return dateOrder;
        }
        if (left.orderIndex != right.orderIndex) {
            return left.orderIndex < right.orderIndex ? NSOrderedAscending : NSOrderedDescending;
        }
        return [left.name localizedCaseInsensitiveCompare:right.name];
    }];
    NSInteger maximum = self.edge == MOSAICDockEdgeBottom
        ? kMaximumHorizontalDockApplications : kMaximumVerticalDockApplications;
    if (sorted.count <= (NSUInteger)maximum) return sorted;
    return [sorted subarrayWithRange:NSMakeRange(0, (NSUInteger)maximum)];
}

- (void)reloadApplications {
    [self.separatorWidthConstraint setActive:NO];
    [self.separatorHeightConstraint setActive:NO];
    self.separatorWidthConstraint = nil;
    self.separatorHeightConstraint = nil;

    for (UIView* arranged in [self.stackView.arrangedSubviews copy]) {
        [self.stackView removeArrangedSubview:arranged];
        [arranged removeFromSuperview];
    }

    [self.stackView addArrangedSubview:self.libraryButton];
    [self.stackView addArrangedSubview:self.separatorView];
    if (self.edge == MOSAICDockEdgeBottom) {
        self.separatorWidthConstraint = [self.separatorView.widthAnchor constraintEqualToConstant:1.0];
        self.separatorHeightConstraint = [self.separatorView.heightAnchor constraintEqualToConstant:42.0];
    } else {
        self.separatorWidthConstraint = [self.separatorView.widthAnchor constraintEqualToConstant:42.0];
        self.separatorHeightConstraint = [self.separatorView.heightAnchor constraintEqualToConstant:1.0];
    }
    self.separatorWidthConstraint.active = YES;
    self.separatorHeightConstraint.active = YES;

    for (MOSAICLibraryEntry* entry in [self dockEntries]) {
        MosaicDockApplicationButton* button = [[MosaicDockApplicationButton alloc] initWithFrame:CGRectZero];
        button.entry = entry;
        button.iconView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
        button.accessibilityLabel = entry.name;
        button.accessibilityIdentifier = [kDockButtonEntryIDPrefix stringByAppendingString:entry.entryID];
        NSNumber* state = self.states[entry.entryID];
        button.applicationState = state != nil
            ? (MOSAICDockApplicationState)state.integerValue : MOSAICDockApplicationStateIdle;
        [button addTarget:self action:@selector(applicationTapped:)
         forControlEvents:UIControlEventPrimaryActionTriggered];
        [self.stackView addArrangedSubview:button];
    }

    UIView* spacer = [[UIView alloc] initWithFrame:CGRectZero];
    spacer.translatesAutoresizingMaskIntoConstraints = NO;
    [self.stackView addArrangedSubview:spacer];
    if (self.edge == MOSAICDockEdgeBottom) {
        [[spacer.widthAnchor constraintGreaterThanOrEqualToConstant:4.0] setActive:YES];
    } else {
        [[spacer.heightAnchor constraintGreaterThanOrEqualToConstant:4.0] setActive:YES];
    }
    [self.stackView addArrangedSubview:self.edgeButton];
    [self.stackView addArrangedSubview:self.settingsButton];
}

- (void)setApplicationState:(MOSAICDockApplicationState)state
                 forEntryID:(NSString*)entryID {
    if (entryID.length == 0) return;
    self.states[entryID] = @(state);
    for (UIView* view in self.stackView.arrangedSubviews) {
        if (![view isKindOfClass:MosaicDockApplicationButton.class]) continue;
        MosaicDockApplicationButton* button = (MosaicDockApplicationButton*)view;
        if ([button.entry.entryID isEqualToString:entryID]) {
            button.applicationState = state;
            break;
        }
    }
}

- (void)applicationTapped:(MosaicDockApplicationButton*)sender {
    if (sender.entry != nil) {
        [self.delegate desktopDock:self didActivateEntry:sender.entry];
    }
}

- (void)libraryTapped {
    [self.delegate desktopDockDidRequestLibrary:self];
}

- (void)settingsTapped {
    [self.delegate desktopDockDidRequestSettings:self];
}

- (void)edgeTapped {
    [self.delegate desktopDockDidRequestEdgeChange:self];
}

@end

NS_ASSUME_NONNULL_END
