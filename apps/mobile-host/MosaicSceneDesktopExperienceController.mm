/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus and authoritative terminal presentation cleanup.
 * Changelog:
 * - 2026-08-29: bind start/focus/termination to adaptive runner resource policy.
 * - 2026-08-29: initial concurrent-scene focus/lifecycle ownership.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicRunnerResourceManager.h"

NS_ASSUME_NONNULL_BEGIN

/// Accessors implemented by MosaicDesktopController. Redeclaring this narrow
/// internal surface keeps scene ownership typed without KVC/runtime ivar access.
@interface MosaicDesktopController (MosaicSceneLifecycleHooks)
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
@property(nonatomic, strong, readonly) MosaicDesktopDockView* dockView;
@property(nonatomic, strong, readonly) UILabel* activeContextLabel;
@end

/// Internal experience hooks already implemented by the direct superclass.
@interface MosaicDesktopExperienceController (MosaicSceneLifecycleHooks)
@property(nonatomic, weak, nullable, readonly) MosaicGuestConsoleController* activeMenuGuestController;
- (nullable MosaicDesktopWindowView*)guestWindowForEntryID:(NSString*)entryID;
- (nullable MosaicGuestConsoleController*)guestControllerForWindow:(MosaicDesktopWindowView*)window;
- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(nullable MosaicGuestConsoleController*)controller;
- (void)persistDesktopSession;
@end

@interface MosaicSceneDesktopExperienceController ()
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* sceneFocusedGuestController;
@property(nonatomic, copy, nullable) NSString* sceneFocusedEntryID;
@end

@implementation MosaicSceneDesktopExperienceController

- (void)publishFocusedGuest:(nullable MosaicGuestConsoleController*)controller
                    entryID:(nullable NSString*)entryID {
    NSAssert(NSThread.isMainThread, @"Desktop scene focus is main-thread owned.");
    NSString* normalizedEntryID = controller != nil && entryID.length > 0 ? entryID : nil;
    BOOL sameController = self.sceneFocusedGuestController == controller;
    BOOL sameEntry = (self.sceneFocusedEntryID == normalizedEntryID) ||
        [self.sceneFocusedEntryID isEqualToString:normalizedEntryID];
    if (sameController && sameEntry) return;

    self.sceneFocusedGuestController = controller;
    self.sceneFocusedEntryID = normalizedEntryID;
    [MOSAICRunnerResourceManager.sharedManager noteFocusForGuestController:controller];

    MosaicDesktopFocusedGuestHandler handler = self.focusedGuestDidChangeHandler;
    if (handler != nil) handler(controller, normalizedEntryID);
}

- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller {
    [super createGuestWindowForEntry:entry controller:controller];
    MosaicDesktopWindowView* window = [self guestWindowForEntryID:entry.entryID];
    if (window == nil || controller == nil) return;

    // MosaicDesktopController owns the initial launch callback. Wrap it rather
    // than replacing its semantics; clearing the one-shot property after the
    // first result also breaks the old controller -> block -> controller/window
    // retain cycle for long-running GUI guests.
    void (^baseCompletion)(MOSAICGuestLaunchResult*) = [controller.completionHandler copy];
    __weak __typeof__(self) weakSelf = self;
    __weak MosaicGuestConsoleController* weakController = controller;
    __weak MosaicDesktopWindowView* weakWindow = window;
    NSString* entryID = [entry.entryID copy];
    NSString* entryName = [entry.name copy];

    controller.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        if (baseCompletion != nil) baseCompletion(result);
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        if (liveController != nil) liveController.completionHandler = nil;
        if (self == nil || liveController == nil) return;

        if (result.remainsRunning && result.inputKey.length > 0) {
            [MOSAICRunnerResourceManager.sharedManager guestController:liveController
                                                  didStartWithInputKey:result.inputKey];
            return;
        }
        if (!result.remainsRunning) {
            [MOSAICRunnerResourceManager.sharedManager guestControllerDidTerminate:liveController];
        }

        // The base callback has already removed an immediately terminated
        // presentation. Keep scene focus/menu/session metadata in sync.
        if (self.sceneFocusedGuestController == liveController) {
            [self publishFocusedGuest:nil entryID:nil];
        }
        if (self.activeMenuGuestController == liveController) {
            [self setGuestMenuItems:@[] controller:nil];
        }
        liveController.terminationHandler = nil;
        [self persistDesktopSession];
    };

    controller.terminationHandler = ^(MOSAICGuestLaunchResult* terminal) {
        (void)terminal;
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        MosaicDesktopWindowView* liveWindow = weakWindow;
        if (self == nil || liveController == nil) return;

        [MOSAICRunnerResourceManager.sharedManager guestControllerDidTerminate:liveController];

        // A deterministic entry ID can be relaunched after an older generation
        // exits. Never let that delayed terminal callback tear down the new
        // controller/window for the same app.
        if (self.guestControllers[entryID] != liveController) {
            liveController.terminationHandler = nil;
            return;
        }

        liveController.completionHandler = nil;
        liveController.terminationHandler = nil;
        if (self.sceneFocusedGuestController == liveController) {
            [self publishFocusedGuest:nil entryID:nil];
        }
        if (self.activeMenuGuestController == liveController) {
            [self setGuestMenuItems:@[] controller:nil];
        }

        [self.dockView setApplicationState:MOSAICDockApplicationStateIdle forEntryID:entryID];
        [liveController willMoveToParentViewController:nil];
        [liveController.view removeFromSuperview];
        [liveController removeFromParentViewController];
        [liveWindow removeFromSuperview];
        [self.guestControllers removeObjectForKey:entryID];
        [self.guestWindows removeObjectForKey:entryID];
        if ([self.activeContextLabel.text isEqualToString:entryName]) {
            self.activeContextLabel.text = @"Desktop";
        }
        [self persistDesktopSession];
    };
}

- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestFocus:window];
    MosaicGuestConsoleController* guest = [self guestControllerForWindow:window];
    [self publishFocusedGuest:guest entryID:guest != nil ? window.representedEntryID : nil];
}

- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window {
    MosaicGuestConsoleController* guest = [self guestControllerForWindow:window];
    [super desktopWindowDidRequestMinimize:window];
    if (guest != nil && guest == self.sceneFocusedGuestController) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    MosaicGuestConsoleController* guest = [self guestControllerForWindow:window];
    [super desktopWindowDidRequestClose:window];
    if (guest != nil && guest == self.sceneFocusedGuestController) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

@end

NS_ASSUME_NONNULL_END
