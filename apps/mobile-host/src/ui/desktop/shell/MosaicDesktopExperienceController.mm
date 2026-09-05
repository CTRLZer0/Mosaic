/*
 * Mosaic — desktop experience controller.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mission Control, Spaces, snapping, command palette, guest menus and
 *         presentation-session restore above the desktop runtime presenter.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopExperienceController.h"

#import "MosaicLocalization.h"
#import "MosaicActivityCenter.h"
#import "MosaicCommandPaletteController.h"
#import "MosaicDesktopGuestLaunchCoordinator.h"
#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicFullscreenGestureCoordinator.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicWorkspaceCoordinator.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicSessionOpenEntriesKey = @"MOSAICWorkspaceOpenEntries";
static NSString* const kMosaicRestoreSessionKey = @"MOSAICRestoreDesktopSession";
static CGFloat const kMosaicSnapThreshold = 38.0;

/// Narrow declaration of desktop-presenter hooks intentionally consumed by the
/// experience layer. They remain owned/implemented by MosaicDesktopController.
@interface MosaicDesktopController (MosaicExperienceHooks)
- (CGRect)desktopWorkArea;
- (void)launchEntryOnDesktop:(MOSAICLibraryEntry*)entry;
- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller;
- (void)restoreLibraryWindow;
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
@end

@interface MosaicDesktopExperienceController ()
@property(nonatomic, strong) MosaicWorkspaceCoordinator* workspaceCoordinator;
@property(nonatomic, strong) MosaicFullscreenGestureCoordinator* fullscreenGestureCoordinator;
@property(nonatomic, strong) UIVisualEffectView* guestMenuStrip;
@property(nonatomic, strong) UIStackView* guestMenuStack;
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* activeMenuGuestController;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSString*>* pendingLaunchActivities;
@property(nonatomic, assign) BOOL attemptedSessionRestore;
- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(MosaicGuestConsoleController* _Nullable)controller;
@end

@interface MosaicDesktopExperienceController (MosaicSystemAppsForward)
- (void)openMosaicSettings;
@end

@implementation MosaicDesktopExperienceController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.pendingLaunchActivities = [NSMutableDictionary dictionary];

    self.workspaceCoordinator = [[MosaicWorkspaceCoordinator alloc] initWithHostController:self];
    __weak __typeof__(self) weakSelf = self;
    self.workspaceCoordinator.focusWindowHandler = ^(MosaicDesktopWindowView* window) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self desktopWindowDidRequestFocus:window];
    };

    // The Library starts deliberately hidden. Mark that semantic state as
    // minimized so switching away from Space 0 cannot accidentally reveal it.
    MosaicDesktopWindowView* library = [self desktopWindowWithIdentifier:@"mosaic.library"];
    if (library.hidden) library.minimized = YES;

    self.fullscreenGestureCoordinator = [[MosaicFullscreenGestureCoordinator alloc]
        initWithHostController:self];
    self.fullscreenGestureCoordinator.verticalGestureHandler = ^(NSInteger direction) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        if (direction > 0) [self.workspaceCoordinator presentMissionControl];
        else [self.workspaceCoordinator showDesktop];
    };

    [self buildGuestMenuStrip];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(persistDesktopSession)
                                               name:UIApplicationWillResignActiveNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(persistDesktopSession)
                                               name:UIApplicationDidEnterBackgroundNotification
                                             object:nil];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self restoreDesktopSessionIfNeeded];
}

#pragma mark - Workspace helpers

- (NSArray<MosaicDesktopWindowView*>*)desktopWindows {
    NSMutableArray* windows = [NSMutableArray array];
    for (UIView* view in self.view.subviews) {
        if ([view isKindOfClass:MosaicDesktopWindowView.class]) [windows addObject:view];
    }
    return windows;
}

- (MosaicDesktopWindowView*)desktopWindowWithIdentifier:(NSString*)identifier {
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if ([window.windowIdentifier isEqualToString:identifier]) return window;
    }
    return nil;
}

- (MosaicDesktopWindowView*)guestWindowForEntryID:(NSString*)entryID {
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if ([window.representedEntryID isEqualToString:entryID]) return window;
    }
    return nil;
}

- (MosaicGuestConsoleController*)guestControllerForWindow:(MosaicDesktopWindowView*)window {
    if (window == nil) return nil;
    for (UIViewController* child in self.childViewControllers) {
        if (![child isKindOfClass:MosaicGuestConsoleController.class]) continue;
        if (child.view != nil && [child.view isDescendantOfView:window.contentView]) {
            return (MosaicGuestConsoleController*)child;
        }
    }
    return nil;
}

- (CGRect)desktopWorkArea {
    CGRect work = [super desktopWorkArea];
    if (!self.guestMenuStrip.hidden) {
        CGFloat reserve = 38.0;
        work.origin.y += reserve;
        work.size.height = MAX(0.0, work.size.height - reserve);
    }
    return work;
}

- (void)desktopWindow:(MosaicDesktopWindowView*)window didFinishMovingWithFrame:(CGRect)frame {
    if (window == nil || window.isZoomed) return;
    CGRect work = [self desktopWorkArea];
    if (CGRectIsEmpty(work)) return;

    BOOL nearLeft = CGRectGetMinX(frame) <= CGRectGetMinX(work) + kMosaicSnapThreshold;
    BOOL nearRight = CGRectGetMaxX(frame) >= CGRectGetMaxX(work) - kMosaicSnapThreshold;
    BOOL nearTop = CGRectGetMinY(frame) <= CGRectGetMinY(work) + kMosaicSnapThreshold;
    BOOL nearBottom = CGRectGetMaxY(frame) >= CGRectGetMaxY(work) - kMosaicSnapThreshold;
    MosaicWindowSnapZone zone = MosaicWindowSnapZoneNone;
    if (nearTop && nearLeft) zone = MosaicWindowSnapZoneTopLeft;
    else if (nearTop && nearRight) zone = MosaicWindowSnapZoneTopRight;
    else if (nearBottom && nearLeft) zone = MosaicWindowSnapZoneBottomLeft;
    else if (nearBottom && nearRight) zone = MosaicWindowSnapZoneBottomRight;
    else if (nearTop) zone = MosaicWindowSnapZoneMaximize;
    else if (nearLeft) zone = MosaicWindowSnapZoneLeft;
    else if (nearRight) zone = MosaicWindowSnapZoneRight;

    if (zone == MosaicWindowSnapZoneMaximize) {
        [self desktopWindowDidRequestToggleZoom:window];
        return;
    }
    CGRect target = [self.workspaceCoordinator frameForSnapZone:zone inWorkArea:work];
    if (CGRectIsNull(target)) {
        [self.workspaceCoordinator persistWindowState];
        return;
    }
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:@"MOSAICReduceMotion"];
    void (^changes)(void) = ^{ window.frame = target; };
    if (reduceMotion) changes();
    else [UIView animateWithDuration:0.18 delay:0 options:UIViewAnimationOptionBeginFromCurrentState |
          UIViewAnimationOptionCurveEaseOut animations:changes completion:nil];
    [self.workspaceCoordinator persistWindowState];
}

#pragma mark - Presenter hook extensions

- (void)launchEntryOnDesktop:(MOSAICLibraryEntry*)entry {
    if (entry == nil) return;
    if ([self guestWindowForEntryID:entry.entryID] == nil &&
        self.pendingLaunchActivities[entry.entryID] == nil) {
        NSString* activity = [MosaicActivityCenter.sharedCenter
            beginActivityWithTitle:MOSAICLF(@"ui.desktop_experience_controller.launching_format", entry.name)
                             detail:MOSAICL(@"ui.desktop_experience_controller.launching_detail")];
        self.pendingLaunchActivities[entry.entryID] = activity;
        __weak __typeof__(self) weakSelf = self;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(60.0 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            NSString* stillPending = self.pendingLaunchActivities[entry.entryID];
            if (stillPending != nil && [self guestWindowForEntryID:entry.entryID] == nil) {
                [MosaicActivityCenter.sharedCenter finishActivity:stillPending success:NO
                                                           detail:MOSAICL(@"ui.desktop_experience_controller.launch_timeout_detail")];
                [self.pendingLaunchActivities removeObjectForKey:entry.entryID];
            }
        });
    }
    [super launchEntryOnDesktop:entry];
}

- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller {
    [super createGuestWindowForEntry:entry controller:controller];
    MosaicDesktopWindowView* window = [self guestWindowForEntryID:entry.entryID];
    if (window != nil) {
        window.spaceIdentifier = [NSString stringWithFormat:@"space.%ld",
            (long)self.workspaceCoordinator.currentSpaceIndex];
        [self.workspaceCoordinator restoreWindowStateForWindow:window];
        if (window.isMinimized) {
            window.hidden = YES;
            window.alpha = 0.0;
        }
        [self.workspaceCoordinator applyCurrentSpaceVisibility];
        [self.workspaceCoordinator persistWindowState];
    }
    NSString* activity = self.pendingLaunchActivities[entry.entryID];
    if (activity != nil) {
        [MosaicActivityCenter.sharedCenter finishActivity:activity success:YES detail:MOSAICL(@"ui.desktop_experience_controller.guest_window_ready")];
        [self.pendingLaunchActivities removeObjectForKey:entry.entryID];
    }
}

- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestFocus:window];
    [self.workspaceCoordinator persistWindowState];
    MosaicGuestConsoleController* guest = [self guestControllerForWindow:window];
    if (guest == nil) {
        [self setGuestMenuItems:@[] controller:nil];
        return;
    }
    __weak __typeof__(self) weakSelf = self;
    [guest requestGuestMenuSnapshot:^(NSArray<NSDictionary*>* items) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || [self guestControllerForWindow:window] != guest) return;
        [self setGuestMenuItems:items controller:guest];
    }];
}

- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestMinimize:window];
    if ([self guestControllerForWindow:window] == self.activeMenuGuestController) {
        [self setGuestMenuItems:@[] controller:nil];
    }
    [self.workspaceCoordinator persistWindowState];
}

- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestToggleZoom:window];
    [self.workspaceCoordinator persistWindowState];
}

- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestClose:window];
    [self.workspaceCoordinator persistWindowState];
}

#pragma mark - Guest menu bar

- (void)buildGuestMenuStrip {
    self.guestMenuStrip = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial]];
    self.guestMenuStrip.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestMenuStrip.layer.cornerRadius = 16.0;
    self.guestMenuStrip.layer.cornerCurve = kCACornerCurveContinuous;
    self.guestMenuStrip.clipsToBounds = YES;
    self.guestMenuStrip.hidden = YES;
    self.guestMenuStrip.alpha = 0.0;
    [self.view addSubview:self.guestMenuStrip];

    UIScrollView* scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.showsHorizontalScrollIndicator = NO;
    [self.guestMenuStrip.contentView addSubview:scroll];

    self.guestMenuStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.guestMenuStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestMenuStack.axis = UILayoutConstraintAxisHorizontal;
    self.guestMenuStack.alignment = UIStackViewAlignmentCenter;
    self.guestMenuStack.spacing = 2.0;
    [scroll addSubview:self.guestMenuStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.guestMenuStrip.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:52.0],
        [self.guestMenuStrip.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:18.0],
        [self.guestMenuStrip.trailingAnchor constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-18.0],
        [self.guestMenuStrip.heightAnchor constraintEqualToConstant:34.0],
        [scroll.topAnchor constraintEqualToAnchor:self.guestMenuStrip.contentView.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:self.guestMenuStrip.contentView.bottomAnchor],
        [scroll.leadingAnchor constraintEqualToAnchor:self.guestMenuStrip.contentView.leadingAnchor constant:5.0],
        [scroll.trailingAnchor constraintEqualToAnchor:self.guestMenuStrip.contentView.trailingAnchor constant:-5.0],
        [self.guestMenuStack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor],
        [self.guestMenuStack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor],
        [self.guestMenuStack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor],
        [self.guestMenuStack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor],
        [self.guestMenuStack.heightAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
    ]];
}

- (UIMenuElement*)menuElementForDescriptor:(NSDictionary*)descriptor
                                controller:(MosaicGuestConsoleController*)controller {
    if (![descriptor isKindOfClass:NSDictionary.class] || [descriptor[@"hidden"] boolValue]) return nil;
    if ([descriptor[@"separator"] boolValue]) return nil;
    NSString* title = [descriptor[@"title"] isKindOfClass:NSString.class] ? descriptor[@"title"] : @"";
    NSArray* children = [descriptor[@"children"] isKindOfClass:NSArray.class] ? descriptor[@"children"] : @[];
    if (children.count > 0) {
        NSMutableArray<UIMenuElement*>* elements = [NSMutableArray array];
        for (NSDictionary* child in children) {
            UIMenuElement* element = [self menuElementForDescriptor:child controller:controller];
            if (element != nil) [elements addObject:element];
        }
        return [UIMenu menuWithTitle:title children:elements];
    }

    NSArray<NSNumber*>* path = [descriptor[@"path"] isKindOfClass:NSArray.class]
        ? descriptor[@"path"] : @[];
    __weak MosaicGuestConsoleController* weakController = controller;
    UIAction* action = [UIAction actionWithTitle:title image:nil identifier:nil handler:^(__kindof UIAction* item) {
        (void)item;
        [weakController performGuestMenuCommandPath:path];
    }];
    if (![descriptor[@"enabled"] boolValue]) action.attributes = UIMenuElementAttributesDisabled;
    NSInteger state = [descriptor[@"state"] integerValue];
    action.state = state > 0 ? UIMenuElementStateOn : state < 0 ? UIMenuElementStateMixed : UIMenuElementStateOff;
    return action;
}

- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(MosaicGuestConsoleController* _Nullable)controller {
    for (UIView* view in self.guestMenuStack.arrangedSubviews.copy) {
        [self.guestMenuStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    self.activeMenuGuestController = controller;

    for (NSDictionary* descriptor in items) {
        if (![descriptor isKindOfClass:NSDictionary.class] || [descriptor[@"hidden"] boolValue] ||
            [descriptor[@"separator"] boolValue]) continue;
        NSString* title = [descriptor[@"title"] isKindOfClass:NSString.class] ? descriptor[@"title"] : @"";
        NSArray* children = [descriptor[@"children"] isKindOfClass:NSArray.class] ? descriptor[@"children"] : @[];
        NSMutableArray<UIMenuElement*>* menuChildren = [NSMutableArray array];
        if (children.count > 0) {
            for (NSDictionary* child in children) {
                UIMenuElement* element = [self menuElementForDescriptor:child controller:controller];
                if (element != nil) [menuChildren addObject:element];
            }
        } else {
            UIMenuElement* rootAction = [self menuElementForDescriptor:descriptor controller:controller];
            if (rootAction != nil) [menuChildren addObject:rootAction];
        }
        UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
        configuration.title = title.length > 0 ? title : MOSAICL(@"ui.desktop_experience_controller.menu");
        configuration.baseForegroundColor = UIColor.labelColor;
        configuration.contentInsets = NSDirectionalEdgeInsetsMake(3.0, 7.0, 3.0, 7.0);
        button.configuration = configuration;
        button.menu = [UIMenu menuWithTitle:@"" children:menuChildren];
        button.showsMenuAsPrimaryAction = YES;
        [self.guestMenuStack addArrangedSubview:button];
    }

    BOOL shouldShow = controller != nil && self.guestMenuStack.arrangedSubviews.count > 0;
    BOOL changed = self.guestMenuStrip.hidden == shouldShow;
    if (shouldShow) self.guestMenuStrip.hidden = NO;
    self.guestMenuStrip.alpha = shouldShow ? 1.0 : 0.0;
    if (!shouldShow) self.guestMenuStrip.hidden = YES;
    if (changed) {
        CGRect work = [self desktopWorkArea];
        for (MosaicDesktopWindowView* window in [self desktopWindows]) {
            if (window.isZoomed && !window.isMinimized && !window.hidden) window.frame = work;
        }
    }
    [self.view bringSubviewToFront:self.guestMenuStrip];
}

#pragma mark - Command palette / keyboard workflow

- (NSArray<UIKeyCommand*>* _Nullable)keyCommands {
    return @[
        [UIKeyCommand keyCommandWithInput:@" " modifierFlags:UIKeyModifierCommand
                                   action:@selector(showCommandPalette:)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputUpArrow modifierFlags:UIKeyModifierControl
                                   action:@selector(showMissionControl:)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputDownArrow modifierFlags:UIKeyModifierControl
                                   action:@selector(showDesktopCommand:)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputLeftArrow
                            modifierFlags:UIKeyModifierControl | UIKeyModifierAlternate
                                   action:@selector(previousSpaceCommand:)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputRightArrow
                            modifierFlags:UIKeyModifierControl | UIKeyModifierAlternate
                                   action:@selector(nextSpaceCommand:)],
    ];
}

- (void)showCommandPalette:(id)sender {
    (void)sender;
    __weak __typeof__(self) weakSelf = self;
    NSArray* actions = @[
        [MosaicCommandPaletteAction actionWithIdentifier:@"mission-control"
            title:MOSAICL(@"ui.desktop_experience_controller.mission_control") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.mission_control")
            symbol:@"rectangle.3.group" handler:^{ [weakSelf.workspaceCoordinator presentMissionControl]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"show-desktop"
            title:MOSAICL(@"ui.desktop_experience_controller.show_desktop") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.show_desktop")
            symbol:@"macwindow.on.rectangle" handler:^{ [weakSelf.workspaceCoordinator showDesktop]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"library"
            title:MOSAICL(@"ui.desktop_experience_controller.application_library") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.library")
            symbol:@"square.grid.2x2" handler:^{ [weakSelf restoreLibraryWindow]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"activity"
            title:MOSAICL(@"ui.desktop_experience_controller.activity_center") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.activity")
            symbol:@"clock.arrow.circlepath" handler:^{ [weakSelf presentActivityCenter]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"settings"
            title:MOSAICL(@"system_app.settings") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.settings")
            symbol:@"gearshape" handler:^{ [weakSelf openMosaicSettings]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"add-space"
            title:MOSAICL(@"ui.desktop_experience_controller.new_desktop") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.new_desktop")
            symbol:@"plus.rectangle.on.rectangle" handler:^{ [weakSelf.workspaceCoordinator addSpace]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"next-space"
            title:MOSAICL(@"ui.desktop_experience_controller.next_desktop") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.next_desktop")
            symbol:@"arrow.right.square" handler:^{ [weakSelf.workspaceCoordinator cycleSpaceByOffset:1]; }],
        [MosaicCommandPaletteAction actionWithIdentifier:@"previous-space"
            title:MOSAICL(@"ui.desktop_experience_controller.previous_desktop") subtitle:MOSAICL(@"ui.desktop_experience_controller.subtitle.previous_desktop")
            symbol:@"arrow.left.square" handler:^{ [weakSelf.workspaceCoordinator cycleSpaceByOffset:-1]; }],
    ];
    MosaicCommandPaletteController* palette = [[MosaicCommandPaletteController alloc]
        initWithApplications:MOSAICLibraryManager.sharedManager.apps
             applicationOpen:^(MOSAICLibraryEntry* entry) { [weakSelf launchEntryOnDesktop:entry]; }
                     actions:actions];
    palette.modalPresentationStyle = UIModalPresentationFormSheet;
    palette.preferredContentSize = CGSizeMake(720.0, 520.0);
    [self presentViewController:palette animated:YES completion:nil];
}

- (void)showMissionControl:(id)sender { (void)sender; [self.workspaceCoordinator presentMissionControl]; }
- (void)showDesktopCommand:(id)sender { (void)sender; [self.workspaceCoordinator showDesktop]; }
- (void)previousSpaceCommand:(id)sender { (void)sender; [self.workspaceCoordinator cycleSpaceByOffset:-1]; }
- (void)nextSpaceCommand:(id)sender { (void)sender; [self.workspaceCoordinator cycleSpaceByOffset:1]; }

- (void)desktopDockDidRequestSpaces:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self.workspaceCoordinator presentMissionControl];
}

- (void)presentActivityCenter {
    MosaicActivityCenterController* controller = [[MosaicActivityCenterController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:controller];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    navigation.preferredContentSize = CGSizeMake(620.0, 560.0);
    [self presentViewController:navigation animated:YES completion:nil];
}

#pragma mark - Session restore

- (void)persistDesktopSession {
    [self.workspaceCoordinator persistWindowState];
    NSMutableArray<NSString*>* entries = [NSMutableArray array];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if (window.representedEntryID.length > 0 && ![entries containsObject:window.representedEntryID]) {
            [entries addObject:window.representedEntryID];
        }
    }
    [NSUserDefaults.standardUserDefaults setObject:entries forKey:kMosaicSessionOpenEntriesKey];
}

- (BOOL)sessionRestoreEnabled {
    if ([NSUserDefaults.standardUserDefaults objectForKey:kMosaicRestoreSessionKey] == nil) return YES;
    return [NSUserDefaults.standardUserDefaults boolForKey:kMosaicRestoreSessionKey];
}

- (void)restoreDesktopSessionIfNeeded {
    if (self.attemptedSessionRestore) return;
    self.attemptedSessionRestore = YES;
    if (![self sessionRestoreEnabled]) return;
    if (getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER") != NULL || getenv("MOSAIC_AUTOTEST_IMPORT_PATH") != NULL) return;

    NSArray<NSString*>* entryIDs = [NSUserDefaults.standardUserDefaults arrayForKey:kMosaicSessionOpenEntriesKey];
    if (entryIDs.count == 0) return;
    NSMutableArray<MOSAICLibraryEntry*>* entries = [NSMutableArray array];
    for (NSString* entryID in entryIDs) {
        for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
            if ([entry.entryID isEqualToString:entryID]) { [entries addObject:entry]; break; }
        }
    }
    if (entries.count == 0) return;

    BOOL concurrent = MosaicDesktopGuestLaunchCoordinator.sharedCoordinator.supportsConcurrentIsolatedGuests;
    NSUInteger restoreCount = concurrent ? entries.count : MIN((NSUInteger)1, entries.count);
    for (NSUInteger index = 0; index < restoreCount; ++index) {
        MOSAICLibraryEntry* entry = entries[index];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.30 * index * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{ [self launchEntryOnDesktop:entry]; });
    }
}

@end

NS_ASSUME_NONNULL_END
