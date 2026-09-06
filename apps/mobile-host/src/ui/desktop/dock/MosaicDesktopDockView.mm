/*
 * Mosaic — desktop application dock.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Liquid-Glass-capable dock with pinned and live application state.
 * Changelog:
 * - 2026-08-29: add Store as a first-class system application.
 * - 2026-08-29: add app context menus for reopen, hide, terminate and pinning.
 * - 2026-08-29: add direct dock-hide action and shaped context previews.
 * - 2026-08-29: add first-class Files and Terminal system-app launchers.
 * - 2026-08-28: show user-pinned applications plus unpinned running sessions.
 * - 2026-08-28: prefer Liquid Glass when the host SDK/runtime exposes it.
 * - 2026-08-28: bound dock capacity by orientation for landscape iPads.
 */
#import "MosaicDesktopDockView.h"

#import <objc/message.h>

#import "MosaicDesktopLayoutStore.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kDockButtonEntryIDPrefix = @"dev.mosaic.dock.app.";
static const CGFloat kDockIconSize = 52.0;
static const NSInteger kMaximumVerticalDockApplications = 6;
static const NSInteger kMaximumHorizontalDockApplications = 9;

static UIVisualEffect* MOSAICDockMaterialEffect(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect respondsToSelector:NSSelectorFromString(@"setInteractive:")]) {
            typedef void (*Setter)(id, SEL, BOOL);
            ((Setter)objc_msgSend)(effect, NSSelectorFromString(@"setInteractive:"), YES);
        }
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial];
}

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
    self.indicatorView.backgroundColor = applicationState == MOSAICDockApplicationStateMinimized
        ? UIColor.secondaryLabelColor : UIColor.labelColor;
}

@end

@interface MosaicDesktopDockView () <UIContextMenuInteractionDelegate>
@property(nonatomic, strong) UIVisualEffectView* materialView;
@property(nonatomic, strong) UIStackView* stackView;
@property(nonatomic, strong) UIButton* libraryButton;
@property(nonatomic, strong) UIButton* filesButton;
@property(nonatomic, strong) UIButton* terminalButton;
@property(nonatomic, strong) UIButton* storeButton;
@property(nonatomic, strong) UIButton* spacesButton;
@property(nonatomic, strong) UIButton* settingsButton;
@property(nonatomic, strong) UIButton* edgeButton;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* states;
@end

@implementation MosaicDesktopDockView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.translatesAutoresizingMaskIntoConstraints = NO;
    self.states = [NSMutableDictionary dictionary];
    self.layer.cornerRadius = 28.0;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.layer.shadowColor = UIColor.blackColor.CGColor;
    self.layer.shadowOpacity = 0.20;
    self.layer.shadowRadius = 22.0;
    self.layer.shadowOffset = CGSizeMake(0.0, 10.0);

    self.materialView = [[UIVisualEffectView alloc] initWithEffect:MOSAICDockMaterialEffect()];
    self.materialView.translatesAutoresizingMaskIntoConstraints = NO;
    self.materialView.layer.cornerRadius = 28.0;
    self.materialView.layer.cornerCurve = kCACornerCurveContinuous;
    self.materialView.clipsToBounds = YES;
    [self addSubview:self.materialView];

    self.stackView = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.stackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.stackView.alignment = UIStackViewAlignmentCenter;
    self.stackView.spacing = 4.0;
    [self.materialView.contentView addSubview:self.stackView];

    self.libraryButton = [self chromeButtonWithImage:@"square.grid.2x2.fill"
                                        accessibility:MOSAICL(@"ui.desktop_experience_controller.application_library")
                                               action:@selector(libraryTapped)];
    self.filesButton = [self chromeButtonWithImage:@"folder.fill"
                                      accessibility:MOSAICL(@"desktop.dock.files")
                                             action:@selector(filesTapped)];
    self.terminalButton = [self chromeButtonWithImage:@"terminal.fill"
                                         accessibility:MOSAICL(@"desktop.dock.terminal")
                                                action:@selector(terminalTapped)];
    self.storeButton = [self chromeButtonWithImage:@"bag.fill"
                                      accessibility:MOSAICL(@"desktop.dock.store")
                                             action:@selector(storeTapped)];
    self.spacesButton = [self chromeButtonWithImage:@"rectangle.3.group.fill"
                                       accessibility:MOSAICL(@"desktop.dock.desktop")
                                              action:@selector(spacesTapped)];
    self.settingsButton = [self chromeButtonWithImage:@"gearshape.fill"
                                         accessibility:MOSAICL(@"desktop.dock.settings")
                                                action:@selector(settingsTapped)];
    self.edgeButton = [self chromeButtonWithImage:@"arrow.left.and.right"
                                      accessibility:MOSAICL(@"desktop.dock.move")
                                             action:@selector(edgeTapped)];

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
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(layoutStoreChanged:)
                                               name:MOSAICDesktopLayoutDidChangeNotification
                                             object:nil];
    [self reloadApplications];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)layoutStoreChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadApplications];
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

- (NSArray<MOSAICLibraryEntry*>*)runningUnpinnedEntries {
    NSMutableArray<MOSAICLibraryEntry*>* result = [NSMutableArray array];
    MOSAICDesktopLayoutStore* layout = MOSAICDesktopLayoutStore.sharedStore;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        NSNumber* state = self.states[entry.entryID];
        if (state == nil || state.integerValue == MOSAICDockApplicationStateIdle ||
            [layout isEntryPinnedToDock:entry]) {
            continue;
        }
        [result addObject:entry];
    }
    [result sortUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* left, MOSAICLibraryEntry* right) {
        if (left.lastLaunchAt != nil || right.lastLaunchAt != nil) {
            if (left.lastLaunchAt == nil) return NSOrderedDescending;
            if (right.lastLaunchAt == nil) return NSOrderedAscending;
            NSComparisonResult order = [right.lastLaunchAt compare:left.lastLaunchAt];
            if (order != NSOrderedSame) return order;
        }
        return [left.name localizedCaseInsensitiveCompare:right.name];
    }];
    return result;
}

- (UIView*)separatorForCurrentAxis {
    UIView* separator = [[UIView alloc] initWithFrame:CGRectZero];
    separator.translatesAutoresizingMaskIntoConstraints = NO;
    separator.backgroundColor = [UIColor.separatorColor colorWithAlphaComponent:0.65];
    if (self.edge == MOSAICDockEdgeBottom) {
        [separator.widthAnchor constraintEqualToConstant:1.0].active = YES;
        [separator.heightAnchor constraintEqualToConstant:42.0].active = YES;
    } else {
        [separator.widthAnchor constraintEqualToConstant:42.0].active = YES;
        [separator.heightAnchor constraintEqualToConstant:1.0].active = YES;
    }
    return separator;
}

- (void)addApplicationButtonForEntry:(MOSAICLibraryEntry*)entry {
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
    [button addInteraction:[[UIContextMenuInteraction alloc] initWithDelegate:self]];
    [self.stackView addArrangedSubview:button];
}

- (void)reloadApplications {
    for (UIView* arranged in [self.stackView.arrangedSubviews copy]) {
        [self.stackView removeArrangedSubview:arranged];
        [arranged removeFromSuperview];
    }

    [self.stackView addArrangedSubview:self.libraryButton];
    [self.stackView addArrangedSubview:self.filesButton];
    [self.stackView addArrangedSubview:self.terminalButton];
    [self.stackView addArrangedSubview:self.storeButton];
    [self.stackView addArrangedSubview:[self separatorForCurrentAxis]];

    NSArray<MOSAICLibraryEntry*>* pinned = MOSAICDesktopLayoutStore.sharedStore.pinnedDockEntries;
    NSArray<MOSAICLibraryEntry*>* running = [self runningUnpinnedEntries];
    NSInteger maximum = self.edge == MOSAICDockEdgeBottom
        ? kMaximumHorizontalDockApplications : kMaximumVerticalDockApplications;
    NSInteger used = 0;
    for (MOSAICLibraryEntry* entry in pinned) {
        if (used >= maximum) break;
        [self addApplicationButtonForEntry:entry];
        used += 1;
    }
    if (pinned.count > 0 && running.count > 0 && used < maximum) {
        [self.stackView addArrangedSubview:[self separatorForCurrentAxis]];
    }
    for (MOSAICLibraryEntry* entry in running) {
        if (used >= maximum) break;
        [self addApplicationButtonForEntry:entry];
        used += 1;
    }

    UIView* spacer = [[UIView alloc] initWithFrame:CGRectZero];
    spacer.translatesAutoresizingMaskIntoConstraints = NO;
    [self.stackView addArrangedSubview:spacer];
    if (self.edge == MOSAICDockEdgeBottom) {
        [spacer.widthAnchor constraintGreaterThanOrEqualToConstant:4.0].active = YES;
    } else {
        [spacer.heightAnchor constraintGreaterThanOrEqualToConstant:4.0].active = YES;
    }
    [self.stackView addArrangedSubview:self.spacesButton];
    [self.stackView addArrangedSubview:self.edgeButton];
    [self.stackView addArrangedSubview:self.settingsButton];
}

- (void)setApplicationState:(MOSAICDockApplicationState)state
                 forEntryID:(NSString*)entryID {
    if (entryID.length == 0) return;
    self.states[entryID] = @(state);
    BOOL found = NO;
    for (UIView* view in self.stackView.arrangedSubviews) {
        if (![view isKindOfClass:MosaicDockApplicationButton.class]) continue;
        MosaicDockApplicationButton* button = (MosaicDockApplicationButton*)view;
        if ([button.entry.entryID isEqualToString:entryID]) {
            button.applicationState = state;
            found = YES;
            break;
        }
    }
    if (!found || state == MOSAICDockApplicationStateIdle) {
        [self reloadApplications];
    }
}

#pragma mark - App context menus

- (UIContextMenuConfiguration* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
                       configurationForMenuAtLocation:(CGPoint)location {
    (void)location;
    MosaicDockApplicationButton* button = [interaction.view isKindOfClass:MosaicDockApplicationButton.class]
        ? (MosaicDockApplicationButton*)interaction.view : nil;
    MOSAICLibraryEntry* entry = button.entry;
    if (entry == nil) return nil;

    __weak __typeof__(self) weakSelf = self;
    return [UIContextMenuConfiguration configurationWithIdentifier:entry.entryID
                                                   previewProvider:nil
                                                    actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return nil;

        NSMutableArray<UIMenuElement*>* actions = [NSMutableArray array];
        NSString* openTitle = button.applicationState == MOSAICDockApplicationStateMinimized
            ? @"Mostra" : @"Apri";
        [actions addObject:[UIAction actionWithTitle:openTitle
                                               image:[UIImage systemImageNamed:@"arrow.up.forward.app"]
                                          identifier:nil
                                             handler:^(__kindof UIAction* action) {
            (void)action;
            [self.delegate desktopDock:self didActivateEntry:entry];
        }]];

        if (button.applicationState != MOSAICDockApplicationStateIdle) {
            if (button.applicationState != MOSAICDockApplicationStateMinimized &&
                [self.delegate respondsToSelector:@selector(desktopDock:didRequestMinimizeEntry:)]) {
                [actions addObject:[UIAction actionWithTitle:MOSAICL(@"ui.desktop_dock_view.hide")
                                                       image:[UIImage systemImageNamed:@"minus.rectangle"]
                                                  identifier:nil
                                                     handler:^(__kindof UIAction* action) {
                    (void)action;
                    [self.delegate desktopDock:self didRequestMinimizeEntry:entry];
                }]];
            }

            if ([self.delegate respondsToSelector:@selector(desktopDock:didRequestTerminateEntry:)]) {
                UIAction* terminate = [UIAction actionWithTitle:MOSAICL(@"guest.console.terminate")
                                                         image:[UIImage systemImageNamed:@"xmark.circle"]
                                                    identifier:nil
                                                       handler:^(__kindof UIAction* action) {
                    (void)action;
                    [self.delegate desktopDock:self didRequestTerminateEntry:entry];
                }];
                terminate.attributes = UIMenuElementAttributesDestructive;
                [actions addObject:terminate];
            }
        }

        MOSAICDesktopLayoutStore* layout = MOSAICDesktopLayoutStore.sharedStore;
        BOOL pinned = [layout isEntryPinnedToDock:entry];
        [actions addObject:[UIAction actionWithTitle:pinned ? MOSAICL(@"desktop.customize.remove_from_dock") : MOSAICL(@"desktop.customize.pin_to_dock")
                                               image:[UIImage systemImageNamed:pinned ? @"pin.slash" : @"pin"]
                                          identifier:nil
                                             handler:^(__kindof UIAction* action) {
            (void)action;
            [layout setEntry:entry pinnedToDock:!pinned];
        }]];

        if ([self.delegate respondsToSelector:@selector(desktopDockDidRequestHide:)]) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"ui.desktop_dock_view.hide_dock")
                                                   image:[UIImage systemImageNamed:@"dock.rectangle"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [self.delegate desktopDockDidRequestHide:self];
            }]];
        }
        return [UIMenu menuWithTitle:entry.name ?: @"" children:actions];
    }];
}

- (UITargetedPreview* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
    previewForHighlightingMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    (void)configuration;
    MosaicDockApplicationButton* button = [interaction.view isKindOfClass:MosaicDockApplicationButton.class]
        ? (MosaicDockApplicationButton*)interaction.view : nil;
    if (button == nil) return nil;
    UIPreviewParameters* parameters = [[UIPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:button.iconView.bounds cornerRadius:13.0];
    return [[UITargetedPreview alloc] initWithView:button.iconView parameters:parameters];
}

- (UITargetedPreview* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
    previewForDismissingMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    return [self contextMenuInteraction:interaction previewForHighlightingMenuWithConfiguration:configuration];
}

#pragma mark - Actions

- (void)applicationTapped:(MosaicDockApplicationButton*)sender {
    if (sender.entry != nil) [self.delegate desktopDock:self didActivateEntry:sender.entry];
}
- (void)libraryTapped { [self.delegate desktopDockDidRequestLibrary:self]; }
- (void)filesTapped {
    if ([self.delegate respondsToSelector:@selector(desktopDockDidRequestFiles:)])
        [self.delegate desktopDockDidRequestFiles:self];
}
- (void)terminalTapped {
    if ([self.delegate respondsToSelector:@selector(desktopDockDidRequestTerminal:)])
        [self.delegate desktopDockDidRequestTerminal:self];
}
- (void)storeTapped {
    if ([self.delegate respondsToSelector:@selector(desktopDockDidRequestStore:)])
        [self.delegate desktopDockDidRequestStore:self];
}
- (void)spacesTapped {
    if ([self.delegate respondsToSelector:@selector(desktopDockDidRequestSpaces:)])
        [self.delegate desktopDockDidRequestSpaces:self];
}
- (void)settingsTapped { [self.delegate desktopDockDidRequestSettings:self]; }
- (void)edgeTapped { [self.delegate desktopDockDidRequestEdgeChange:self]; }

@end

NS_ASSUME_NONNULL_END
