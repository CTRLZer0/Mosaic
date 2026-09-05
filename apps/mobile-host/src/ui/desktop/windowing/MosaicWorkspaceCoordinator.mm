/*
 * Mosaic — desktop workspace coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mission Control, Spaces, show-desktop and persistent window layout.
 * Changelog:
 * - 2026-08-29: persist a selectable primary Space and publish direct Space selection.
 * - 2026-08-29: defer primary-Space pill rebuilds until the tap event unwinds.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicWorkspaceCoordinator.h"

#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import <objc/message.h>

#import "MosaicDesktopWindowView.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kWorkspaceSpaceCountKey = @"MOSAICWorkspaceSpaceCount";
static NSString* const kWorkspaceCurrentSpaceKey = @"MOSAICWorkspaceCurrentSpace";
static NSString* const kWorkspacePrimarySpaceKey = @"MOSAICWorkspacePrimarySpace";
static NSString* const kWorkspaceWindowStateKey = @"MOSAICWorkspaceWindowState";
static NSString* const kWorkspaceDidChangeSpaceNotification =
    @"dev.mosaic.workspace.did-change-space";
static NSInteger const kWorkspaceMaximumSpaces = 8;

static UIVisualEffect* MOSAICWorkspaceGlassEffect(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
}

static UIView* _Nullable MOSAICWorkspaceMenuBar(UIViewController* hostController) {
    @try {
        id candidate = [hostController valueForKey:@"menuBar"];
        return [candidate isKindOfClass:UIView.class] ? candidate : nil;
    } @catch (__unused NSException* exception) {
        return nil;
    }
}

@interface MosaicMissionControlCard : UIControl
@property(nonatomic, weak) MosaicDesktopWindowView* representedWindow;
@end
@implementation MosaicMissionControlCard
@end

@interface MosaicWorkspaceCoordinator ()
@property(nonatomic, weak) UIViewController* hostController;
@property(nonatomic, readwrite) NSInteger currentSpaceIndex;
@property(nonatomic, readwrite) NSInteger spaceCount;
@property(nonatomic, readwrite) NSInteger primarySpaceIndex;
@property(nonatomic, strong, nullable) UIVisualEffectView* missionControlOverlay;
@property(nonatomic, strong, nullable) UIStackView* spacesBar;
@property(nonatomic, strong, nullable) UIView* cardsContainer;
@end

@implementation MosaicWorkspaceCoordinator

- (instancetype)initWithHostController:(UIViewController*)hostController {
    self = [super init];
    if (!self) return nil;
    _hostController = hostController;
    [hostController loadViewIfNeeded];
    NSInteger storedCount = [NSUserDefaults.standardUserDefaults integerForKey:kWorkspaceSpaceCountKey];
    NSInteger storedCurrent = [NSUserDefaults.standardUserDefaults integerForKey:kWorkspaceCurrentSpaceKey];
    NSInteger storedPrimary = [NSUserDefaults.standardUserDefaults integerForKey:kWorkspacePrimarySpaceKey];
    _spaceCount = MIN(MAX(storedCount, 1), kWorkspaceMaximumSpaces);
    _currentSpaceIndex = MIN(MAX(storedCurrent, 0), _spaceCount - 1);
    _primarySpaceIndex = MIN(MAX(storedPrimary, 0), _spaceCount - 1);
    return self;
}

- (NSString*)identifierForSpaceIndex:(NSInteger)index {
    return [NSString stringWithFormat:@"space.%ld", (long)MAX(0, index)];
}

- (NSArray<MosaicDesktopWindowView*>*)desktopWindows {
    NSMutableArray<MosaicDesktopWindowView*>* windows = [NSMutableArray array];
    for (UIView* view in self.hostController.view.subviews) {
        if ([view isKindOfClass:MosaicDesktopWindowView.class]) {
            [windows addObject:(MosaicDesktopWindowView*)view];
        }
    }
    return windows;
}

- (NSArray<MosaicDesktopWindowView*>*)windowsForCurrentSpace {
    NSString* identifier = [self identifierForSpaceIndex:self.currentSpaceIndex];
    NSMutableArray* windows = [NSMutableArray array];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if ([window.spaceIdentifier isEqualToString:identifier]) [windows addObject:window];
    }
    return windows;
}

- (nullable MosaicDesktopWindowView*)fullscreenWindowForSpaceIndex:(NSInteger)index {
    NSString* identifier = [self identifierForSpaceIndex:index];
    MosaicDesktopWindowView* fullscreen = nil;
    NSInteger members = 0;
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if (![window.spaceIdentifier isEqualToString:identifier] || window.isMinimized) continue;
        ++members;
        if (window.isZoomed) fullscreen = window;
    }
    return (fullscreen != nil && members == 1) ? fullscreen : nil;
}

- (NSString*)titleForSpaceIndex:(NSInteger)index {
    MosaicDesktopWindowView* fullscreen = [self fullscreenWindowForSpaceIndex:index];
    if (fullscreen.titleLabel.text.length > 0) return fullscreen.titleLabel.text;
    return MOSAICLF(@"desktop.workspace.desktop_format", (long)index + 1);
}

- (void)persistWorkspaceMetadata {
    [NSUserDefaults.standardUserDefaults setInteger:self.spaceCount forKey:kWorkspaceSpaceCountKey];
    [NSUserDefaults.standardUserDefaults setInteger:self.currentSpaceIndex forKey:kWorkspaceCurrentSpaceKey];
    [NSUserDefaults.standardUserDefaults setInteger:self.primarySpaceIndex forKey:kWorkspacePrimarySpaceKey];
}

- (void)addSpace {
    if (self.spaceCount >= kWorkspaceMaximumSpaces) return;
    self.spaceCount += 1;
    self.currentSpaceIndex = self.spaceCount - 1;
    [self persistWorkspaceMetadata];
    [self applyCurrentSpaceVisibility];
    [self rebuildMissionControlIfVisible];
    [NSNotificationCenter.defaultCenter
        postNotificationName:kWorkspaceDidChangeSpaceNotification object:self];
}

- (NSInteger)insertSpaceAfterIndex:(NSInteger)index {
    if (self.spaceCount >= kWorkspaceMaximumSpaces) return -1;
    const NSInteger clamped = MIN(MAX(index, 0), self.spaceCount - 1);
    const NSInteger insertAt = clamped + 1;
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        NSArray<NSString*>* components = [window.spaceIdentifier componentsSeparatedByString:@"."];
        const NSInteger space = components.count == 2 ? components.lastObject.integerValue : 0;
        if (space >= insertAt) {
            window.spaceIdentifier = [self identifierForSpaceIndex:space + 1];
        }
    }
    if (self.primarySpaceIndex >= insertAt) self.primarySpaceIndex += 1;
    if (self.currentSpaceIndex >= insertAt) self.currentSpaceIndex += 1;
    self.spaceCount += 1;
    [self persistWorkspaceMetadata];
    [self persistWindowState];
    [self applyCurrentSpaceVisibility];
    [self rebuildMissionControlIfVisible];
    return insertAt;
}

- (void)removeCurrentSpace {
    if (self.spaceCount <= 1 || self.currentSpaceIndex == self.primarySpaceIndex) return;
    NSInteger removed = self.currentSpaceIndex;
    NSInteger destination = removed > 0 ? removed - 1 : 0;
    [self removeSpaceAtIndex:removed preferredDestinationIndex:destination];
}

- (void)selectSpaceAtIndex:(NSInteger)index {
    if (index < 0 || index >= self.spaceCount || index == self.currentSpaceIndex) return;
    self.currentSpaceIndex = index;
    [self persistWorkspaceMetadata];
    [self applyCurrentSpaceVisibility];
    [self rebuildMissionControlIfVisible];
    [NSNotificationCenter.defaultCenter
        postNotificationName:kWorkspaceDidChangeSpaceNotification object:self];
}

- (void)cycleSpaceByOffset:(NSInteger)offset {
    if (offset == 0 || self.spaceCount <= 1) return;
    // Spaces are a bounded desktop list. Do not wrap from the first desktop
    // to the last (or vice versa), which made a swipe look like it created a
    // new desktop beyond the user's current range.
    NSInteger next = MIN(MAX(self.currentSpaceIndex + offset, 0), self.spaceCount - 1);
    [self selectSpaceAtIndex:next];
}

- (void)setPrimarySpaceIndex:(NSInteger)index {
    if (index < 0 || index >= self.spaceCount || index == self.primarySpaceIndex) return;
    self.primarySpaceIndex = index;
    [self persistWorkspaceMetadata];
    [self rebuildMissionControlIfVisible];
}

- (void)moveWindow:(MosaicDesktopWindowView*)window toSpaceIndex:(NSInteger)spaceIndex {
    if (window == nil || spaceIndex < 0 || spaceIndex >= self.spaceCount) return;
    window.spaceIdentifier = [self identifierForSpaceIndex:spaceIndex];
    [self applyCurrentSpaceVisibility];
    [self persistWindowState];
}

- (void)applyCurrentSpaceVisibility {
    NSString* current = [self identifierForSpaceIndex:self.currentSpaceIndex];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        BOOL belongs = [window.spaceIdentifier isEqualToString:current];
        if (!belongs) {
            window.hidden = YES;
            continue;
        }
        if (!window.isMinimized) {
            window.hidden = NO;
            window.alpha = 1.0;
        }
    }
}

#pragma mark - Mission Control

- (void)presentMissionControl {
    if (self.missionControlOverlay != nil || self.hostController.view == nil) return;
    UIBlurEffect* blur = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterialDark];
    UIVisualEffectView* overlay = [[UIVisualEffectView alloc] initWithEffect:blur];
    overlay.frame = self.hostController.view.bounds;
    overlay.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    overlay.alpha = 0.0;
    overlay.accessibilityViewIsModal = YES;
    self.missionControlOverlay = overlay;
    [self.hostController.view addSubview:overlay];

    UITapGestureRecognizer* dismiss = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(missionControlBackgroundTapped:)];
    dismiss.cancelsTouchesInView = NO;
    [overlay.contentView addGestureRecognizer:dismiss];

    [self buildMissionControlContents];
    // Desktop's menu bar is kept above ordinary windows. Mission Control must
    // be the top-most surface while it is open so its Space controls cannot be
    // obscured by that chrome (or by the Dock).
    [self.hostController.view bringSubviewToFront:overlay];
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:@"MOSAICReduceMotion"];
    if (reduceMotion) overlay.alpha = 1.0;
    else [UIView animateWithDuration:MOSAICAppleDuration(MOSAICAppleMotionDurationStandard) animations:^{ overlay.alpha = 1.0; }];
}

- (void)buildMissionControlContents {
    UIVisualEffectView* overlay = self.missionControlOverlay;
    if (overlay == nil) return;
    for (UIView* view in overlay.contentView.subviews.copy) {
        [view removeFromSuperview];
    }

    UIStackView* spaces = [[UIStackView alloc] initWithFrame:CGRectZero];
    spaces.translatesAutoresizingMaskIntoConstraints = NO;
    spaces.axis = UILayoutConstraintAxisHorizontal;
    spaces.alignment = UIStackViewAlignmentCenter;
    spaces.distribution = UIStackViewDistributionFillProportionally;
    spaces.spacing = 8.0;
    self.spacesBar = spaces;
    [overlay.contentView addSubview:spaces];

    for (NSInteger index = 0; index < self.spaceCount; ++index) {
        BOOL current = index == self.currentSpaceIndex;
        BOOL primary = index == self.primarySpaceIndex;
        UIVisualEffectView* spacePill = [[UIVisualEffectView alloc]
            initWithEffect:MOSAICWorkspaceGlassEffect()];
        spacePill.translatesAutoresizingMaskIntoConstraints = NO;
        MOSAICAppleApplyContinuousCorner(spacePill.layer, MOSAICAppleRadiusWindow());
        spacePill.layer.borderWidth = 0.6;
        spacePill.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.18].CGColor;
        spacePill.clipsToBounds = YES;
        [spacePill.heightAnchor constraintEqualToConstant:38.0].active = YES;
        spacePill.contentView.backgroundColor = current
            ? [UIColor.systemBlueColor colorWithAlphaComponent:0.42]
            : [UIColor.clearColor colorWithAlphaComponent:0.01];

        UIStackView* pillContents = [[UIStackView alloc] initWithFrame:CGRectZero];
        pillContents.translatesAutoresizingMaskIntoConstraints = NO;
        pillContents.axis = UILayoutConstraintAxisHorizontal;
        pillContents.alignment = UIStackViewAlignmentCenter;
        pillContents.spacing = 2.0;
        [spacePill.contentView addSubview:pillContents];

        UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
        configuration.title = [self titleForSpaceIndex:index];
        configuration.baseForegroundColor = current ? UIColor.whiteColor : UIColor.labelColor;
        configuration.contentInsets = NSDirectionalEdgeInsetsMake(6.0, 11.0, 6.0, 4.0);
        button.configuration = configuration;
        button.accessibilityLabel = configuration.title;
        button.tag = index;
        [button addTarget:self action:@selector(spaceButtonTapped:)
         forControlEvents:UIControlEventPrimaryActionTriggered];
        [pillContents addArrangedSubview:button];

        const BOOL fullscreenSpace = [self fullscreenWindowForSpaceIndex:index] != nil;
        if (!fullscreenSpace) {
        UIButton* primaryButton = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration* primaryConfiguration =
            [UIButtonConfiguration plainButtonConfiguration];
        primaryConfiguration.image = [UIImage systemImageNamed:primary ? @"star.fill" : @"star"];
        primaryConfiguration.baseForegroundColor = primary
            ? UIColor.systemYellowColor : UIColor.secondaryLabelColor;
        primaryConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 4.0, 4.0, 4.0);
        primaryButton.configuration = primaryConfiguration;
        primaryButton.accessibilityLabel = primary
            ? MOSAICLF(@"desktop.workspace.main_format", (long)index + 1)
            : MOSAICLF(@"desktop.workspace.set_main_format", (long)index + 1);
        primaryButton.tag = index;
        [primaryButton addTarget:self action:@selector(primarySpaceButtonTapped:)
                 forControlEvents:UIControlEventPrimaryActionTriggered];
        [primaryButton.widthAnchor constraintEqualToConstant:30.0].active = YES;
        [primaryButton.heightAnchor constraintEqualToConstant:32.0].active = YES;
        [pillContents addArrangedSubview:primaryButton];

        UIButton* remove = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration* removeConfiguration =
            [UIButtonConfiguration plainButtonConfiguration];
        removeConfiguration.image = [UIImage systemImageNamed:@"xmark"];
        removeConfiguration.baseForegroundColor = current
            ? [UIColor.whiteColor colorWithAlphaComponent:0.90] : UIColor.secondaryLabelColor;
        removeConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 5.0, 4.0, 8.0);
        remove.configuration = removeConfiguration;
        remove.enabled = !primary;
        remove.alpha = primary ? 0.35 : 1.0;
        remove.accessibilityLabel = primary
            ? MOSAICLF(@"desktop.workspace.main_cannot_delete_format", (long)index + 1)
            : MOSAICLF(@"desktop.workspace.delete_format", (long)index + 1);
        remove.tag = index;
        [remove addTarget:self action:@selector(removeSpaceButtonTapped:)
         forControlEvents:UIControlEventPrimaryActionTriggered];
        [remove.widthAnchor constraintEqualToConstant:28.0].active = YES;
        [remove.heightAnchor constraintEqualToConstant:32.0].active = YES;
        [pillContents addArrangedSubview:remove];
        }

        [NSLayoutConstraint activateConstraints:@[
            [pillContents.topAnchor constraintEqualToAnchor:spacePill.contentView.topAnchor],
            [pillContents.bottomAnchor constraintEqualToAnchor:spacePill.contentView.bottomAnchor],
            [pillContents.leadingAnchor constraintEqualToAnchor:spacePill.contentView.leadingAnchor],
            [pillContents.trailingAnchor constraintEqualToAnchor:spacePill.contentView.trailingAnchor],
        ]];
        [spaces addArrangedSubview:spacePill];
    }
    UIButton* addSpace = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* addConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    addConfiguration.image = [UIImage systemImageNamed:@"plus.circle.fill"];
    addConfiguration.baseForegroundColor = UIColor.labelColor;
    addSpace.configuration = addConfiguration;
    addSpace.accessibilityLabel = MOSAICL(@"ui.workspace_coordinator.add_desktop");
    [addSpace addTarget:self action:@selector(addSpaceTapped)
       forControlEvents:UIControlEventPrimaryActionTriggered];
    [spaces addArrangedSubview:addSpace];

    UIView* cards = [[UIView alloc] initWithFrame:CGRectZero];
    cards.translatesAutoresizingMaskIntoConstraints = NO;
    self.cardsContainer = cards;
    [overlay.contentView addSubview:cards];

    UIView* menuBar = MOSAICWorkspaceMenuBar(self.hostController);
    [NSLayoutConstraint activateConstraints:@[
        // Leave the native Mosaic menu bar clear. Previously the Space
        // buttons were laid out at the safe-area top and ended up underneath
        // the translucent bar, making them look disabled and untappable.
        menuBar != nil
            ? [spaces.topAnchor constraintEqualToAnchor:menuBar.bottomAnchor constant:14.0]
            : [spaces.topAnchor constraintEqualToAnchor:overlay.contentView.safeAreaLayoutGuide.topAnchor constant:16.0],
        [spaces.centerXAnchor constraintEqualToAnchor:overlay.contentView.centerXAnchor],
        [spaces.leadingAnchor constraintGreaterThanOrEqualToAnchor:overlay.contentView.leadingAnchor constant:20.0],
        [spaces.trailingAnchor constraintLessThanOrEqualToAnchor:overlay.contentView.trailingAnchor constant:-20.0],
        [cards.topAnchor constraintEqualToAnchor:spaces.bottomAnchor constant:22.0],
        [cards.leadingAnchor constraintEqualToAnchor:overlay.contentView.safeAreaLayoutGuide.leadingAnchor constant:26.0],
        [cards.trailingAnchor constraintEqualToAnchor:overlay.contentView.safeAreaLayoutGuide.trailingAnchor constant:-26.0],
        [cards.bottomAnchor constraintEqualToAnchor:overlay.contentView.safeAreaLayoutGuide.bottomAnchor constant:-26.0],
    ]];
    [overlay layoutIfNeeded];
    [self layoutMissionControlCards];
    [self.hostController.view bringSubviewToFront:overlay];
}

- (void)layoutMissionControlCards {
    UIView* container = self.cardsContainer;
    if (container == nil) return;
    NSArray<MosaicDesktopWindowView*>* windows = [self windowsForCurrentSpace];
    NSMutableArray<MosaicDesktopWindowView*>* visible = [NSMutableArray array];
    for (MosaicDesktopWindowView* window in windows) {
        if (!window.isMinimized) [visible addObject:window];
    }
    if (visible.count == 0) {
        UILabel* label = [[UILabel alloc] initWithFrame:container.bounds];
        label.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        label.text = MOSAICL(@"ui.workspace_coordinator.no_windows_on_this_desktop");
        label.textAlignment = NSTextAlignmentCenter;
        label.textColor = UIColor.secondaryLabelColor;
        label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
        [container addSubview:label];
        return;
    }

    NSInteger columns = visible.count <= 2 ? visible.count : (visible.count <= 4 ? 2 : 3);
    NSInteger rows = (NSInteger)ceil((double)visible.count / (double)MAX(columns, 1));
    CGFloat gap = 18.0;
    CGFloat cellWidth = (container.bounds.size.width - gap * MAX(columns - 1, 0)) / MAX(columns, 1);
    CGFloat cellHeight = (container.bounds.size.height - gap * MAX(rows - 1, 0)) / MAX(rows, 1);

    [visible enumerateObjectsUsingBlock:^(MosaicDesktopWindowView* window, NSUInteger index, BOOL* stop) {
        (void)stop;
        NSInteger row = (NSInteger)index / MAX(columns, 1);
        NSInteger column = (NSInteger)index % MAX(columns, 1);
        CGRect frame = CGRectMake(column * (cellWidth + gap), row * (cellHeight + gap),
                                  cellWidth, cellHeight);
        MosaicMissionControlCard* card = [[MosaicMissionControlCard alloc] initWithFrame:frame];
        card.representedWindow = window;
        card.backgroundColor = [UIColor.secondarySystemBackgroundColor colorWithAlphaComponent:0.72];
        MOSAICAppleApplyContinuousCorner(card.layer, MOSAICAppleRadiusWindow());
        card.clipsToBounds = YES;
        [card addTarget:self action:@selector(missionControlCardTapped:)
       forControlEvents:UIControlEventPrimaryActionTriggered];

        UIView* snapshot = [window snapshotViewAfterScreenUpdates:NO];
        if (snapshot != nil) {
            CGFloat titleHeight = 36.0;
            CGFloat availableHeight = MAX(1.0, frame.size.height - titleHeight - 12.0);
            CGFloat sx = frame.size.width / MAX(1.0, window.bounds.size.width);
            CGFloat sy = availableHeight / MAX(1.0, window.bounds.size.height);
            CGFloat scale = MIN(sx, sy);
            snapshot.transform = CGAffineTransformMakeScale(scale, scale);
            snapshot.center = CGPointMake(frame.size.width * 0.5,
                                          titleHeight + availableHeight * 0.5);
            snapshot.userInteractionEnabled = NO;
            [card addSubview:snapshot];
        }
        UILabel* title = [[UILabel alloc] initWithFrame:CGRectMake(14.0, 7.0,
            MAX(1.0, frame.size.width - 28.0), 24.0)];
        title.text = window.titleLabel.text ?: @"Mosaic";
        title.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
        title.textColor = UIColor.labelColor;
        title.textAlignment = NSTextAlignmentCenter;
        title.lineBreakMode = NSLineBreakByTruncatingTail;
        title.userInteractionEnabled = NO;
        [card addSubview:title];
        [container addSubview:card];
    }];
}

- (void)missionControlBackgroundTapped:(UITapGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateEnded) return;
    UIView* target = gesture.view;
    CGPoint point = [gesture locationInView:target];

    // The background recognizer deliberately keeps receiving touches from
    // controls so taps outside an application card can dismiss Mission
    // Control. Space controls are part of the overlay too, however: tapping
    // a desktop selector or its delete button must not dismiss the manager
    // underneath the control action (especially while the contents are being
    // rebuilt after a deletion).
    UIView* spaces = self.spacesBar;
    if (spaces != nil) {
        CGRect converted = [target convertRect:spaces.bounds fromView:spaces];
        if (CGRectContainsPoint(converted, point)) return;
    }
    for (UIView* view in self.cardsContainer.subviews) {
        CGRect converted = [target convertRect:view.bounds fromView:view];
        if (CGRectContainsPoint(converted, point)) return;
    }
    [self dismissMissionControl];
}

- (void)missionControlCardTapped:(MosaicMissionControlCard*)card {
    MosaicDesktopWindowView* window = card.representedWindow;
    [self dismissMissionControl];
    if (window != nil && self.focusWindowHandler != nil) self.focusWindowHandler(window);
}

- (void)spaceButtonTapped:(UIButton*)sender {
    NSInteger target = sender.tag;
    if (target < 0 || target >= self.spaceCount) return;
    [self selectSpaceAtIndex:target];
    [self.hostController.view bringSubviewToFront:self.missionControlOverlay];
}

- (void)primarySpaceButtonTapped:(UIButton*)sender {
    NSInteger target = sender.tag;
    if (target < 0 || target >= self.spaceCount) return;

    // Rebuilding the pill row removes the button that is currently dispatching
    // this UIControl event. Defer the mutation until UIKit has finished
    // delivering the tap so the old control hierarchy is never torn down from
    // inside its own action (which could otherwise terminate the host app).
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || self.missionControlOverlay == nil) return;
        [self setPrimarySpaceIndex:target];
        [self.hostController.view bringSubviewToFront:self.missionControlOverlay];
    });
}

- (void)removeSpaceButtonTapped:(UIButton*)sender {
    if (self.spaceCount <= 1) return;
    NSInteger target = sender.tag;
    if (target < 0 || target >= self.spaceCount) return;
    if (target == self.primarySpaceIndex) return;

    // Prefer the previous desktop, falling back to the next one for Desktop 1.
    NSInteger destination = target > 0 ? target - 1 : 0;
    [self removeSpaceAtIndex:target preferredDestinationIndex:destination];
}

- (void)addSpaceTapped {
    [self addSpace];
}

- (void)dismissMissionControl {
    UIVisualEffectView* overlay = self.missionControlOverlay;
    if (overlay == nil) return;
    self.missionControlOverlay = nil;
    self.spacesBar = nil;
    self.cardsContainer = nil;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:@"MOSAICReduceMotion"];
    if (reduceMotion) [overlay removeFromSuperview];
    else [UIView animateWithDuration:MOSAICAppleDuration(MOSAICAppleMotionDurationStandard) animations:^{ overlay.alpha = 0.0; }
        completion:^(BOOL finished) { (void)finished; [overlay removeFromSuperview]; }];
}

- (void)rebuildMissionControlIfVisible {
    if (self.missionControlOverlay != nil) [self buildMissionControlContents];
}

- (void)showDesktop {
    for (MosaicDesktopWindowView* window in [self windowsForCurrentSpace]) {
        if (!window.isMinimized) {
            id<MosaicDesktopWindowViewDelegate> delegate = window.delegate;
            [delegate desktopWindowDidRequestMinimize:window];
        }
    }
}

#pragma mark - Snapping

- (CGRect)frameForSnapZone:(MosaicWindowSnapZone)zone inWorkArea:(CGRect)workArea {
    if (CGRectIsEmpty(workArea) || zone == MosaicWindowSnapZoneNone) return CGRectNull;
    CGFloat gap = 5.0;
    CGRect area = CGRectInset(workArea, gap, gap);
    CGFloat halfWidth = floor((area.size.width - gap) * 0.5);
    CGFloat halfHeight = floor((area.size.height - gap) * 0.5);
    switch (zone) {
        case MosaicWindowSnapZoneLeft:
            return CGRectMake(area.origin.x, area.origin.y, halfWidth, area.size.height);
        case MosaicWindowSnapZoneRight:
            return CGRectMake(CGRectGetMaxX(area) - halfWidth, area.origin.y,
                              halfWidth, area.size.height);
        case MosaicWindowSnapZoneTopLeft:
            return CGRectMake(area.origin.x, area.origin.y, halfWidth, halfHeight);
        case MosaicWindowSnapZoneTopRight:
            return CGRectMake(CGRectGetMaxX(area) - halfWidth, area.origin.y,
                              halfWidth, halfHeight);
        case MosaicWindowSnapZoneBottomLeft:
            return CGRectMake(area.origin.x, CGRectGetMaxY(area) - halfHeight,
                              halfWidth, halfHeight);
        case MosaicWindowSnapZoneBottomRight:
            return CGRectMake(CGRectGetMaxX(area) - halfWidth, CGRectGetMaxY(area) - halfHeight,
                              halfWidth, halfHeight);
        case MosaicWindowSnapZoneMaximize:
            return area;
        case MosaicWindowSnapZoneNone:
            break;
    }
    return CGRectNull;
}

#pragma mark - Persistence

- (void)persistWindowState {
    NSMutableDictionary* state = [NSMutableDictionary dictionary];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if (window.windowIdentifier.length == 0) continue;
        state[window.windowIdentifier] = @{
            @"frame": NSStringFromCGRect(window.frame),
            @"space": window.spaceIdentifier ?: @"space.0",
            @"minimized": @(window.isMinimized),
            @"zoomed": @(window.isZoomed),
            @"entry": window.representedEntryID ?: @"",
        };
    }
    [NSUserDefaults.standardUserDefaults setObject:state forKey:kWorkspaceWindowStateKey];
    [self persistWorkspaceMetadata];
}

- (void)restoreWindowStateForWindow:(MosaicDesktopWindowView*)window {
    if (window.windowIdentifier.length == 0) return;
    NSDictionary* all = [NSUserDefaults.standardUserDefaults dictionaryForKey:kWorkspaceWindowStateKey];
    NSDictionary* state = [all[window.windowIdentifier] isKindOfClass:NSDictionary.class]
        ? all[window.windowIdentifier] : nil;
    // Guest window identifiers are deterministic (guest.<entry-id>), while the
    // Library identifier is stable as well. Fall back to entry identity when a
    // migration changed the presentation identifier.
    if (state == nil && window.representedEntryID.length > 0) {
        for (NSDictionary* candidate in all.allValues) {
            if ([candidate[@"entry"] isEqualToString:window.representedEntryID]) {
                state = candidate;
                break;
            }
        }
    }
    if (state == nil) return;
    NSString* frameString = [state[@"frame"] isKindOfClass:NSString.class] ? state[@"frame"] : nil;
    CGRect frame = frameString.length > 0 ? CGRectFromString(frameString) : CGRectNull;
    if (!CGRectIsNull(frame) && !CGRectIsEmpty(frame)) window.frame = frame;
    NSString* space = [state[@"space"] isKindOfClass:NSString.class] ? state[@"space"] : nil;
    if (space.length > 0) window.spaceIdentifier = space;
    window.zoomed = [state[@"zoomed"] boolValue];
    // Minimized state is restored by the desktop presenter after the child
    // controller has been attached; setting the semantic flag here is safe.
    window.minimized = [state[@"minimized"] boolValue];
}

@end

NS_ASSUME_NONNULL_END
