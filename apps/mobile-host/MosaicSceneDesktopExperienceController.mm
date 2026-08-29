/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus and authoritative terminal presentation cleanup.
 * Changelog:
 * - 2026-08-29: make Close request exact process termination instead of presentation-only minimize.
 * - 2026-08-29: centralize launch/termination resource accounting in the embedded guest controller.
 * - 2026-08-29: bind start/focus/termination to adaptive runner resource policy.
 * - 2026-08-29: initial concurrent-scene focus/lifecycle ownership.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopController+GuestLifecycle.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicGuestConsoleController+Lifecycle.h"
#import "MosaicRunnerResourceManager.h"

NS_ASSUME_NONNULL_BEGIN

/// Accessors implemented by MosaicDesktopController. Redeclaring this narrow
/// internal surface keeps scene ownership typed without KVC/runtime ivar access.
@interface MosaicDesktopController (MosaicSceneLifecycleHooks)
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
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

    // Keep the presenter's launch bookkeeping while the embedded controller
    // owns global reservation/session accounting. This layer owns only scene
    // focus and presentation cleanup.
    void (^baseCompletion)(MOSAICGuestLaunchResult*) = [controller.completionHandler copy];
    __weak __typeof__(self) weakSelf = self;
    __weak MosaicGuestConsoleController* weakController = controller;
    __weak MosaicDesktopWindowView* weakWindow = window;
    NSString* entryID = [entry.entryID copy];

    controller.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        if (baseCompletion != nil) baseCompletion(result);
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        if (liveController != nil) liveController.completionHandler = nil;
        if (self == nil || liveController == nil) return;

        if (!result.remainsRunning) {
            if (self.sceneFocusedGuestController == liveController) {
                [self publishFocusedGuest:nil entryID:nil];
            }
            if (self.activeMenuGuestController == liveController) {
                [self setGuestMenuItems:@[] controller:nil];
            }
            liveController.terminationHandler = nil;
            [self persistDesktopSession];
        }
    };

    controller.terminationHandler = ^(MOSAICGuestLaunchResult* terminal) {
        (void)terminal;
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        MosaicDesktopWindowView* liveWindow = weakWindow;
        if (self == nil || liveController == nil || liveWindow == nil) return;

        // A deterministic entry ID can be relaunched after an older generation
        // exits. Never let that delayed terminal callback tear down the new
        // controller/window for the same app.
        if (self.guestControllers[entryID] != liveController ||
            self.guestWindows[entryID] != liveWindow) {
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

        [self mosaicRemoveTerminalGuestForEntryID:entryID
                                           window:liveWindow
                                       controller:liveController];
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
    if (guest == nil) {
        [super desktopWindowDidRequestClose:window];
        return;
    }

    // Close is process lifecycle; Minimize is presentation lifecycle. Once a
    // generation-bound input key exists, request a real cold transition and
    // hide the presentation while the authoritative terminal response arrives.
    BOOL accepted = [guest requestGuestProcessTerminationWithReason:
        @"Chiusura dell'applicazione richiesta dall'utente."];
    if (accepted) {
        [super desktopWindowDidRequestMinimize:window];
    } else {
        // During pre-launch preparation there is no process identity to stop.
        // Preserve the safe historical behavior instead of targeting another
        // session or guessing a PlugInKit process.
        [super desktopWindowDidRequestClose:window];
    }
    if (guest == self.sceneFocusedGuestController) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

@end

NS_ASSUME_NONNULL_END
