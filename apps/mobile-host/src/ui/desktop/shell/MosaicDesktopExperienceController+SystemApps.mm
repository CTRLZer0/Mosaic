/*
 * Mosaic — desktop system applications integration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: first-class Files, Terminal, Store and Settings windows inside Spaces/Mission Control.
 * Changelog:
 * - 2026-09-04: keep Settings on the shared desktop window controls and add a Retina hairline title-bar divider.
 * - 2026-09-04: present Settings as a first-class movable macOS-style desktop window.
 * - 2026-08-29: embed Store in its own navigation controller so search/account chrome remains visible.
 * - 2026-08-29: promote Store to a first-class desktop system application.
 * - 2026-08-29: initial integration.
 */
#import "MosaicDesktopExperienceController.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicLocalization.h"
#import "MosaicGridController.h"
#import "MosaicSettingsSidebarController.h"
#import "MosaicStoreController.h"
#import "MosaicSystemFilesController.h"
#import "MosaicSystemTerminalController.h"
#import "MosaicWorkspaceCoordinator.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicFilesWindowIdentifier = @"mosaic.system.files";
static NSString* const kMosaicTerminalWindowIdentifier = @"mosaic.system.terminal";
static NSString* const kMosaicStoreWindowIdentifier = @"mosaic.system.store";
static NSString* const kMosaicSettingsWindowIdentifier = @"mosaic.system.settings";

static UIColor* MOSAICSettingsChromeColor(BOOL sidebar) {
    return [UIColor colorWithDynamicProvider:^UIColor* (UITraitCollection* traits) {
        if (traits.userInterfaceStyle == UIUserInterfaceStyleDark) {
            return sidebar
                ? [UIColor colorWithRed:0.090 green:0.102 blue:0.112 alpha:0.96]
                : [UIColor colorWithRed:0.125 green:0.139 blue:0.149 alpha:0.94];
        }
        return sidebar
            ? [UIColor colorWithRed:0.945 green:0.950 blue:0.955 alpha:0.96]
            : [UIColor colorWithRed:0.925 green:0.930 blue:0.936 alpha:0.94];
    }];
}

static void MOSAICStyleSettingsWindowChrome(MosaicDesktopWindowView* window, UIView* navigationAccessory) {
    window.titleLabel.hidden = YES;
    @try {
        UIVisualEffectView* titleBar = [window valueForKey:@"titleBar"];
        if (![titleBar isKindOfClass:UIVisualEffectView.class]) return;
        UIView* left = [[UIView alloc] initWithFrame:CGRectZero];
        left.translatesAutoresizingMaskIntoConstraints = NO;
        left.backgroundColor = MOSAICSettingsChromeColor(YES);
        [titleBar.contentView insertSubview:left atIndex:0];
        UIView* right = [[UIView alloc] initWithFrame:CGRectZero];
        right.translatesAutoresizingMaskIntoConstraints = NO;
        right.backgroundColor = MOSAICSettingsChromeColor(NO);
        [titleBar.contentView insertSubview:right atIndex:0];
        UIView* divider = [[UIView alloc] initWithFrame:CGRectZero];
        divider.translatesAutoresizingMaskIntoConstraints = NO;
        divider.backgroundColor = [UIColor.separatorColor colorWithAlphaComponent:0.50];
        [titleBar.contentView insertSubview:divider aboveSubview:left];

        if (navigationAccessory != nil) {
            [titleBar.contentView addSubview:navigationAccessory];
            [NSLayoutConstraint activateConstraints:@[
                [navigationAccessory.leadingAnchor constraintEqualToAnchor:divider.trailingAnchor constant:12.0],
                [navigationAccessory.centerYAnchor constraintEqualToAnchor:titleBar.contentView.centerYAnchor],
            ]];
        }

        [NSLayoutConstraint activateConstraints:@[
            [left.leadingAnchor constraintEqualToAnchor:titleBar.contentView.leadingAnchor],
            [left.topAnchor constraintEqualToAnchor:titleBar.contentView.topAnchor],
            [left.bottomAnchor constraintEqualToAnchor:titleBar.contentView.bottomAnchor],
            [left.widthAnchor constraintEqualToConstant:320.0],
            [divider.leadingAnchor constraintEqualToAnchor:left.trailingAnchor],
            [divider.topAnchor constraintEqualToAnchor:titleBar.contentView.topAnchor],
            [divider.bottomAnchor constraintEqualToAnchor:titleBar.contentView.bottomAnchor],
            [divider.widthAnchor constraintEqualToConstant:(1.0 / UIScreen.mainScreen.scale)],
            [right.leadingAnchor constraintEqualToAnchor:divider.trailingAnchor],
            [right.trailingAnchor constraintEqualToAnchor:titleBar.contentView.trailingAnchor],
            [right.topAnchor constraintEqualToAnchor:titleBar.contentView.topAnchor],
            [right.bottomAnchor constraintEqualToAnchor:titleBar.contentView.bottomAnchor],
        ]];
    } @catch (__unused NSException* exception) {
    }
}

@interface MosaicDesktopExperienceController (MosaicSystemAppsPrivate)
@property(nonatomic, strong) MosaicWorkspaceCoordinator* workspaceCoordinator;
- (CGRect)desktopWorkArea;
- (NSArray<MosaicDesktopWindowView*>*)desktopWindows;
- (nullable MosaicDesktopWindowView*)desktopWindowWithIdentifier:(NSString*)identifier;
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
@end

@implementation MosaicDesktopExperienceController (MosaicSystemApps)

- (void)mosaic_restoreSystemWindow:(MosaicDesktopWindowView*)window {
    if (window == nil) return;
    window.minimized = NO;
    window.hidden = NO;
    window.alpha = 1.0;
    window.transform = CGAffineTransformIdentity;
    window.spaceIdentifier = [NSString stringWithFormat:@"space.%ld",
        (long)self.workspaceCoordinator.currentSpaceIndex];
    [self.workspaceCoordinator applyCurrentSpaceVisibility];
    [self desktopWindowDidRequestFocus:window];
    [self.workspaceCoordinator persistWindowState];
}

- (MosaicDesktopWindowView*)mosaic_createSystemWindowWithIdentifier:(NSString*)identifier
                                                              title:(NSString*)title
                                                             symbol:(NSString*)symbol
                                                         controller:(UIViewController*)controller
                                                               size:(CGSize)size {
    MosaicDesktopWindowView* existing = [self desktopWindowWithIdentifier:identifier];
    if (existing != nil) {
        [self mosaic_restoreSystemWindow:existing];
        return existing;
    }

    UIImage* icon = [UIImage systemImageNamed:symbol];
    MosaicDesktopWindowView* window = [[MosaicDesktopWindowView alloc] initWithTitle:title icon:icon];
    window.windowIdentifier = identifier;
    window.delegate = (id<MosaicDesktopWindowViewDelegate>)self;
    window.minimumWindowSize = CGSizeMake(520.0, 360.0);
    window.spaceIdentifier = [NSString stringWithFormat:@"space.%ld",
        (long)self.workspaceCoordinator.currentSpaceIndex];

    CGRect work = [self desktopWorkArea];
    CGFloat width = MIN(MAX(size.width, window.minimumWindowSize.width), MAX(1.0, work.size.width));
    CGFloat height = MIN(MAX(size.height, window.minimumWindowSize.height), MAX(1.0, work.size.height));
    window.frame = CGRectMake(CGRectGetMidX(work) - width * 0.5,
                              CGRectGetMidY(work) - height * 0.5,
                              width, height);
    [self.view addSubview:window];

    [self addChildViewController:controller];
    controller.view.translatesAutoresizingMaskIntoConstraints = NO;
    [window.contentView addSubview:controller.view];
    [NSLayoutConstraint activateConstraints:@[
        [controller.view.topAnchor constraintEqualToAnchor:window.contentView.topAnchor],
        [controller.view.bottomAnchor constraintEqualToAnchor:window.contentView.bottomAnchor],
        [controller.view.leadingAnchor constraintEqualToAnchor:window.contentView.leadingAnchor],
        [controller.view.trailingAnchor constraintEqualToAnchor:window.contentView.trailingAnchor],
    ]];
    [controller didMoveToParentViewController:self];

    [self.workspaceCoordinator restoreWindowStateForWindow:window];
    [self mosaic_restoreSystemWindow:window];
    return window;
}

- (void)openMosaicFilesAtVirtualPath:(NSString*)virtualPath {
    MosaicDesktopWindowView* existing = [self desktopWindowWithIdentifier:kMosaicFilesWindowIdentifier];
    if (existing != nil) {
        for (UIViewController* child in self.childViewControllers) {
            if (![child isKindOfClass:MosaicSystemFilesController.class]) continue;
            if (child.view != nil && [child.view isDescendantOfView:existing.contentView]) {
                [(MosaicSystemFilesController*)child openVirtualPath:virtualPath.length > 0 ? virtualPath : @"/Files"];
                break;
            }
        }
        [self mosaic_restoreSystemWindow:existing];
        return;
    }
    MosaicSystemFilesController* files = [[MosaicSystemFilesController alloc]
        initWithVirtualPath:virtualPath.length > 0 ? virtualPath : @"/Files"];
    [self mosaic_createSystemWindowWithIdentifier:kMosaicFilesWindowIdentifier
                                            title:MOSAICL(@"system_app.files")
                                           symbol:@"folder.fill"
                                       controller:files
                                             size:CGSizeMake(900.0, 610.0)];
}

- (void)openMosaicTerminal {
    MosaicDesktopWindowView* existing = [self desktopWindowWithIdentifier:kMosaicTerminalWindowIdentifier];
    if (existing != nil) {
        [self mosaic_restoreSystemWindow:existing];
        return;
    }
    MosaicSystemTerminalController* terminal = [[MosaicSystemTerminalController alloc] init];
    [self mosaic_createSystemWindowWithIdentifier:kMosaicTerminalWindowIdentifier
                                            title:MOSAICL(@"system_app.terminal")
                                           symbol:@"terminal.fill"
                                       controller:terminal
                                             size:CGSizeMake(760.0, 500.0)];
}

- (void)openMosaicStore {
    MosaicDesktopWindowView* existing = [self desktopWindowWithIdentifier:kMosaicStoreWindowIdentifier];
    if (existing != nil) {
        [self mosaic_restoreSystemWindow:existing];
        return;
    }
    MosaicStoreController* store = [[MosaicStoreController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:store];
    navigation.navigationBar.prefersLargeTitles = NO;
    [self mosaic_createSystemWindowWithIdentifier:kMosaicStoreWindowIdentifier
                                            title:MOSAICL(@"system_app.store")
                                           symbol:@"bag.fill"
                                       controller:navigation
                                             size:CGSizeMake(980.0, 660.0)];
}

- (void)openMosaicSettings {
    MosaicDesktopWindowView* existing =
        [self desktopWindowWithIdentifier:kMosaicSettingsWindowIdentifier];
    if (existing != nil) {
        [self mosaic_restoreSystemWindow:existing];
        return;
    }

    MosaicSettingsWindowController* settings = [[MosaicSettingsWindowController alloc] init];
    MosaicDesktopWindowView* window =
        [self mosaic_createSystemWindowWithIdentifier:kMosaicSettingsWindowIdentifier
                                                title:MOSAICL(@"system_app.settings")
                                               symbol:@""
                                           controller:settings
                                                 size:CGSizeMake(1080.0, 790.0)];
    // Extend the fixed sidebar/detail split through the title bar as macOS does,
    // while keeping Mosaic's native traffic-light controls above the tint.
    MOSAICStyleSettingsWindowChrome(window, settings.titleBarAccessoryView);
    window.minimumWindowSize = CGSizeMake(860.0, 600.0);
}

#pragma mark - Dock system apps

- (void)desktopDockDidRequestFiles:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self openMosaicFilesAtVirtualPath:@"/Files"];
}

- (void)desktopDockDidRequestTerminal:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self openMosaicTerminal];
}

- (void)desktopDockDidRequestStore:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self openMosaicStore];
}

- (void)desktopDockDidRequestSettings:(MosaicDesktopDockView*)dock {
    (void)dock;
    [self openMosaicSettings];
}

- (BOOL)gridControllerDidRequestSettings:(MosaicGridController*)controller {
    (void)controller;
    [self openMosaicSettings];
    return YES;
}

@end

NS_ASSUME_NONNULL_END
