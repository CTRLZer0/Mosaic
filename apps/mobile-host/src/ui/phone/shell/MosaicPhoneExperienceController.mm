/*
 * Mosaic — iPhone experience layer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: snapshot-backed phone app switcher and external-display card.
 * Changelog:
 * - 2026-08-29: use direct guest IOSurface snapshots and compact landscape cards.
 * - 2026-08-29: initial visual switcher implementation.
 */
#import "MosaicPhoneExperienceController.h"

#import <QuartzCore/QuartzCore.h>

#include <math.h>

#import "MosaicExternalDisplayCoordinator.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicPhoneExternalControlController.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicPhoneExternalSurface = @"external-display";

@interface MosaicPhoneController (MosaicExperiencePrivate)
@property(nonatomic, readonly) NSMutableDictionary<NSString*, UIViewController*>* surfaceControllers;
@property(nonatomic, readonly, copy) NSString* activeSurfaceIdentifier;
- (NSArray<NSDictionary*>*)switcherSurfaces;
- (void)activateSurfaceIdentifier:(NSString*)identifier;
- (void)displayController:(UIViewController*)controller
               identifier:(NSString*)identifier
                    title:(NSString*)title;
- (void)showHomeAnimated:(BOOL)animated;
@end

@interface MosaicPhoneSnapshotCard : UIControl
@property(nonatomic, copy) NSString* surfaceIdentifier;
@property(nonatomic, strong) UIImageView* previewView;
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* subtitleLabel;
@end

@implementation MosaicPhoneSnapshotCard
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.backgroundColor = UIColor.secondarySystemBackgroundColor;
    self.layer.cornerRadius = 24.0;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.layer.shadowColor = UIColor.blackColor.CGColor;
    self.layer.shadowOpacity = 0.22;
    self.layer.shadowRadius = 24.0;
    self.layer.shadowOffset = CGSizeMake(0.0, 12.0);

    _previewView = [[UIImageView alloc] initWithFrame:CGRectZero];
    _previewView.translatesAutoresizingMaskIntoConstraints = NO;
    _previewView.contentMode = UIViewContentModeScaleAspectFill;
    _previewView.clipsToBounds = YES;
    _previewView.backgroundColor = UIColor.blackColor;
    _previewView.layer.cornerRadius = 20.0;
    _previewView.layer.cornerCurve = kCACornerCurveContinuous;
    [self addSubview:_previewView];

    _titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    _titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _titleLabel.font = [UIFont systemFontOfSize:17.0 weight:UIFontWeightSemibold];
    _titleLabel.textColor = UIColor.labelColor;
    [self addSubview:_titleLabel];

    _subtitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    _subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _subtitleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    _subtitleLabel.textColor = UIColor.secondaryLabelColor;
    _subtitleLabel.numberOfLines = 2;
    [self addSubview:_subtitleLabel];

    [NSLayoutConstraint activateConstraints:@[
        [_previewView.topAnchor constraintEqualToAnchor:self.topAnchor constant:8.0],
        [_previewView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8.0],
        [_previewView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-8.0],
        [_previewView.bottomAnchor constraintEqualToAnchor:_titleLabel.topAnchor constant:-12.0],
        [_titleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16.0],
        [_titleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16.0],
        [_subtitleLabel.topAnchor constraintEqualToAnchor:_titleLabel.bottomAnchor constant:3.0],
        [_subtitleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16.0],
        [_subtitleLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16.0],
        [_subtitleLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-14.0],
    ]];
    return self;
}
- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    [UIView animateWithDuration:0.12 animations:^{
        self.transform = highlighted ? CGAffineTransformMakeScale(0.97, 0.97)
                                     : CGAffineTransformIdentity;
        self.alpha = highlighted ? 0.82 : 1.0;
    }];
}
@end

@interface MosaicPhoneVisualSwitcherController : UIViewController
- (instancetype)initWithSurfaces:(NSArray<NSDictionary*>*)surfaces
                  snapshotProvider:(UIImage* _Nullable (^)(NSString* identifier))snapshotProvider
                         selection:(void (^)(NSString* identifier))selection;
@end

@interface MosaicPhoneVisualSwitcherController ()
@property(nonatomic, copy) NSArray<NSDictionary*>* surfaces;
@property(nonatomic, copy) UIImage* _Nullable (^snapshotProvider)(NSString* identifier);
@property(nonatomic, copy) void (^selection)(NSString* identifier);
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicPhoneSnapshotCard*>* cards;
@property(nonatomic, strong, nullable) NSTimer* refreshTimer;
@end

@implementation MosaicPhoneVisualSwitcherController

- (instancetype)initWithSurfaces:(NSArray<NSDictionary*>*)surfaces
                  snapshotProvider:(UIImage* _Nullable (^)(NSString*))snapshotProvider
                         selection:(void (^)(NSString*))selection {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _surfaces = [surfaces copy];
        _snapshotProvider = [snapshotProvider copy];
        _selection = [selection copy];
        _cards = [NSMutableDictionary dictionary];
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

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = MOSAICL(@"phone.open_apps");
    title.textColor = UIColor.whiteColor;
    title.font = [UIFont systemFontOfSize:28.0 weight:UIFontWeightBold];
    [blur.contentView addSubview:title];

    UIButton* close = [UIButton buttonWithType:UIButtonTypeSystem];
    close.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* closeConfig = [UIButtonConfiguration filledButtonConfiguration];
    closeConfig.image = [UIImage systemImageNamed:@"xmark"];
    closeConfig.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    close.configuration = closeConfig;
    [close addTarget:self action:@selector(closeTapped)
      forControlEvents:UIControlEventPrimaryActionTriggered];
    [blur.contentView addSubview:close];

    UIScrollView* scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.showsHorizontalScrollIndicator = NO;
    scroll.decelerationRate = UIScrollViewDecelerationRateFast;
    scroll.alwaysBounceHorizontal = YES;
    [blur.contentView addSubview:scroll];

    UIStackView* stack = [[UIStackView alloc] initWithFrame:CGRectZero];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisHorizontal;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 18.0;
    [scroll addSubview:stack];

    CGFloat viewportWidth = MAX(1.0, CGRectGetWidth(self.view.bounds));
    CGFloat viewportHeight = MAX(1.0, CGRectGetHeight(self.view.bounds));
    BOOL landscape = viewportWidth > viewportHeight;
    CGFloat cardWidth = MIN(360.0, MAX(250.0, viewportWidth * (landscape ? 0.58 : 0.78)));
    CGFloat cardHeight = MIN(500.0, MAX(landscape ? 220.0 : 320.0,
                                      viewportHeight * (landscape ? 0.64 : 0.60)));
    for (NSDictionary* descriptor in self.surfaces) {
        NSString* identifier = descriptor[@"id"] ?: @"";
        if (identifier.length == 0) continue;
        MosaicPhoneSnapshotCard* card = [[MosaicPhoneSnapshotCard alloc] initWithFrame:CGRectZero];
        card.surfaceIdentifier = identifier;
        card.titleLabel.text = descriptor[@"title"] ?: @"Mosaic";
        card.subtitleLabel.text = descriptor[@"subtitle"] ?: @"";
        card.previewView.image = self.snapshotProvider ? self.snapshotProvider(identifier) : nil;
        if (card.previewView.image == nil) {
            card.previewView.image = [UIImage systemImageNamed:descriptor[@"symbol"] ?: @"app"];
            card.previewView.contentMode = UIViewContentModeCenter;
            card.previewView.tintColor = UIColor.secondaryLabelColor;
        }
        [card.widthAnchor constraintEqualToConstant:cardWidth].active = YES;
        [card.heightAnchor constraintEqualToConstant:cardHeight].active = YES;
        [card addTarget:self action:@selector(cardTapped:)
       forControlEvents:UIControlEventPrimaryActionTriggered];
        [stack addArrangedSubview:card];
        self.cards[identifier] = card;
    }

    UIPanGestureRecognizer* dismissPan = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(dismissPan:)];
    [self.view addGestureRecognizer:dismissPan];

    [NSLayoutConstraint activateConstraints:@[
        [blur.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [blur.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [blur.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [blur.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [title.topAnchor constraintEqualToAnchor:blur.contentView.safeAreaLayoutGuide.topAnchor constant:22.0],
        [title.leadingAnchor constraintEqualToAnchor:blur.contentView.leadingAnchor constant:22.0],
        [close.centerYAnchor constraintEqualToAnchor:title.centerYAnchor],
        [close.trailingAnchor constraintEqualToAnchor:blur.contentView.trailingAnchor constant:-20.0],
        [close.widthAnchor constraintEqualToConstant:40.0],
        [close.heightAnchor constraintEqualToConstant:40.0],
        [scroll.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:14.0],
        [scroll.leadingAnchor constraintEqualToAnchor:blur.contentView.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:blur.contentView.trailingAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:blur.contentView.safeAreaLayoutGuide.bottomAnchor constant:-14.0],
        [stack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor constant:20.0],
        [stack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor constant:-20.0],
        [stack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor],
        [stack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor],
        [stack.heightAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
    ]];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    self.refreshTimer = [NSTimer scheduledTimerWithTimeInterval:0.75
        target:self selector:@selector(refreshSnapshots) userInfo:nil repeats:YES];
}
- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.refreshTimer invalidate];
    self.refreshTimer = nil;
}
- (void)refreshSnapshots {
    if (self.snapshotProvider == nil) return;
    [self.cards enumerateKeysAndObjectsUsingBlock:^(NSString* identifier,
                                                     MosaicPhoneSnapshotCard* card,
                                                     BOOL* stop) {
        (void)stop;
        UIImage* snapshot = self.snapshotProvider(identifier);
        if (snapshot == nil) return;
        card.previewView.contentMode = UIViewContentModeScaleAspectFill;
        card.previewView.image = snapshot;
    }];
}
- (void)cardTapped:(MosaicPhoneSnapshotCard*)card {
    NSString* identifier = card.surfaceIdentifier;
    if (identifier.length == 0) return;
    void (^selection)(NSString*) = self.selection;
    [self dismissViewControllerAnimated:YES completion:^{ if (selection) selection(identifier); }];
}
- (void)closeTapped { [self dismissViewControllerAnimated:YES completion:nil]; }
- (void)dismissPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateEnded) return;
    CGPoint velocity = [gesture velocityInView:self.view];
    if (velocity.y > 800.0 && fabs(velocity.y) > fabs(velocity.x)) [self closeTapped];
}
@end

@interface MosaicPhoneExperienceController ()
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIImage*>* mosaicSurfaceSnapshots;
@end

@implementation MosaicPhoneExperienceController

- (void)viewDidLoad {
    self.mosaicSurfaceSnapshots = [NSMutableDictionary dictionary];
    [super viewDidLoad];
    dispatch_async(dispatch_get_main_queue(), ^{ [self mosaicCaptureHomeSnapshot]; });
}

- (void)displayController:(UIViewController*)controller identifier:(NSString*)identifier title:(NSString*)title {
    [super displayController:controller identifier:identifier title:title];
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        UIImage* snapshot = [self mosaicSnapshotController:controller];
        if (snapshot != nil && identifier.length > 0) self.mosaicSurfaceSnapshots[identifier] = snapshot;
    });
}

- (void)showHomeAnimated:(BOOL)animated {
    [super showHomeAnimated:animated];
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf mosaicCaptureHomeSnapshot]; });
}

- (void)switcherTapped {
    [self mosaicRefreshActiveSnapshot];
    NSMutableArray<NSDictionary*>* surfaces = [[super switcherSurfaces] mutableCopy];
    if (MosaicExternalDisplayCoordinator.sharedCoordinator.isConnected) {
        [surfaces addObject:@{
            @"id": kMosaicPhoneExternalSurface,
            @"title": MOSAICL(@"phone.external_display"),
            @"subtitle": MOSAICL(@"phone.mosaic_desktop_on_monitor"),
            @"symbol": @"display",
        }];
    }

    __weak __typeof__(self) weakSelf = self;
    MosaicPhoneVisualSwitcherController* switcher = [[MosaicPhoneVisualSwitcherController alloc]
        initWithSurfaces:surfaces
        snapshotProvider:^UIImage* _Nullable(NSString* identifier) {
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return nil;
            if ([identifier isEqualToString:kMosaicPhoneExternalSurface]) {
                return [MosaicExternalDisplayCoordinator.sharedCoordinator snapshotExternalDesktop];
            }
            if ([identifier isEqualToString:self.activeSurfaceIdentifier]) [self mosaicRefreshActiveSnapshot];
            return self.mosaicSurfaceSnapshots[identifier];
        }
        selection:^(NSString* identifier) {
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            if ([identifier isEqualToString:kMosaicPhoneExternalSurface]) {
                if (!MosaicExternalDisplayCoordinator.sharedCoordinator.isConnected) return;
                MosaicPhoneExternalControlController* control = [[MosaicPhoneExternalControlController alloc] init];
                UINavigationController* navigation = [[UINavigationController alloc]
                    initWithRootViewController:control];
                navigation.modalPresentationStyle = UIModalPresentationFullScreen;
                [self presentViewController:navigation animated:YES completion:nil];
                return;
            }
            [self activateSurfaceIdentifier:identifier];
        }];
    [self presentViewController:switcher animated:YES completion:nil];
}

- (void)mosaicRefreshActiveSnapshot {
    NSString* identifier = self.activeSurfaceIdentifier;
    if (identifier.length == 0) return;
    if ([identifier isEqualToString:@"home"]) { [self mosaicCaptureHomeSnapshot]; return; }
    UIViewController* controller = self.surfaceControllers[identifier];
    if (controller == nil || !controller.isViewLoaded) return;
    UIImage* snapshot = [self mosaicSnapshotController:controller];
    if (snapshot != nil) self.mosaicSurfaceSnapshots[identifier] = snapshot;
}

- (nullable UIImage*)mosaicSnapshotController:(UIViewController*)controller {
    if ([controller isKindOfClass:MosaicGuestConsoleController.class]) {
        UIImage* guest = [(MosaicGuestConsoleController*)controller snapshotGuestPresentation];
        if (guest != nil) return guest;
    }
    if ([controller isKindOfClass:UINavigationController.class]) {
        UIViewController* visible = ((UINavigationController*)controller).visibleViewController;
        if ([visible isKindOfClass:MosaicGuestConsoleController.class]) {
            UIImage* guest = [(MosaicGuestConsoleController*)visible snapshotGuestPresentation];
            if (guest != nil) return guest;
        }
    }
    return [self mosaicSnapshotView:controller.view maxWidth:720.0];
}

- (void)mosaicCaptureHomeSnapshot {
    if (!self.isViewLoaded || self.view.window == nil) return;
    UIImage* snapshot = [self mosaicSnapshotView:self.view maxWidth:720.0];
    if (snapshot != nil) self.mosaicSurfaceSnapshots[@"home"] = snapshot;
}

- (nullable UIImage*)mosaicSnapshotView:(UIView*)view maxWidth:(CGFloat)maxWidth {
    if (view == nil || CGRectIsEmpty(view.bounds)) return nil;
    CGSize source = view.bounds.size;
    CGFloat factor = MIN(1.0, maxWidth / MAX(source.width, 1.0));
    CGSize target = CGSizeMake(MAX(1.0, floor(source.width * factor)),
                               MAX(1.0, floor(source.height * factor)));
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = 1.0;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:target format:format];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        CGContextSaveGState(context.CGContext);
        CGContextScaleCTM(context.CGContext, factor, factor);
        [view.layer renderInContext:context.CGContext];
        CGContextRestoreGState(context.CGContext);
    }];
}

@end

NS_ASSUME_NONNULL_END
