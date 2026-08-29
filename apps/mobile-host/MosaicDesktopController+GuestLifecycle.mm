/*
 * Mosaic — desktop guest lifecycle helper.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: removes terminal guest presentation without racing newer instances.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicDesktopController+GuestLifecycle.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDesktopController (GuestLifecyclePrivateAccess)
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
@property(nonatomic, strong) MosaicDesktopDockView* dockView;
@property(nonatomic, strong) UILabel* activeContextLabel;
@end

@implementation MosaicDesktopController (GuestLifecycle)

- (void)mosaicRemoveTerminalGuestForEntryID:(NSString*)entryID
                                      window:(MosaicDesktopWindowView*)window
                                  controller:(MosaicGuestConsoleController*)controller {
    if (entryID.length == 0 || window == nil || controller == nil) return;
    // A terminal response can arrive well after a new generation was launched.
    // Only tear down presentation when both current identities still match.
    if (self.guestWindows[entryID] != window || self.guestControllers[entryID] != controller) return;

    [self.dockView setApplicationState:MOSAICDockApplicationStateIdle forEntryID:entryID];
    [controller willMoveToParentViewController:nil];
    [controller.view removeFromSuperview];
    [controller removeFromParentViewController];
    [window removeFromSuperview];
    [self.guestControllers removeObjectForKey:entryID];
    [self.guestWindows removeObjectForKey:entryID];
    if (window.titleLabel.text.length > 0 &&
        [self.activeContextLabel.text isEqualToString:window.titleLabel.text]) {
        self.activeContextLabel.text = @"Desktop";
    }
}

@end

NS_ASSUME_NONNULL_END
