/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus and authoritative terminal presentation cleanup.
 * Changelog:
 * - 2026-08-29: bind LRU protection to an exact desktop scene owner.
 * - 2026-08-29: remove duplicate launch accounting wrapper from scene presentation.
 * - 2026-08-29: make Close request exact process termination instead of presentation-only minimize.
 * - 2026-08-29: centralize launch/termination resource accounting in the embedded guest controller.
 * - 2026-08-29: bind focus to adaptive runner resource policy.
 * - 2026-08-29: initial concurrent-scene focus/lifecycle ownership.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopController+GuestLifecycle.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicGuestConsoleController+Lifecycle.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerResourceManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDesktopController (MosaicSceneLifecycleHooks)
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong, readonly) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
@end

// These hooks are implemented by MosaicDesktopController and inherited through
// MosaicDesktopExperienceController. Redeclaring them on the immediate
// superclass keeps this scene-owned subclass type-safe without exposing the
// desktop controller's private implementation surface in its public header.
@interface MosaicDesktopExperienceController (MosaicSceneBaseHooks)
- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller;
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
@end

@interface MosaicDesktopExperienceController (MosaicSceneLifecycleHooks)
@property(nonatomic, weak, nullable, readonly) MosaicGuestConsoleController* activeMenuGuestController;
- (nullable MosaicDesktopWindowView*)guestWindowForEntryID:(NSString*)entryID;
- (nullable MosaicGuestConsoleController*)guestControllerForWindow:(MosaicDesktopWindowView*)window;
- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(MosaicGuestConsoleController* _Nullable)controller;
- (void)persistDesktopSession;
@end

@interface MosaicSceneDesktopExperienceController ()
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* sceneFocusedGuestController;
@property(nonatomic, copy, nullable) NSString* sceneFocusedEntryID;
@property(nonatomic, copy, nullable) NSString* runnerFocusOwnerKey;
@end

@implementation MosaicSceneDesktopExperienceController

- (NSString*)mosaicRunnerFocusOwnerKey {
    if (self.runnerFocusOwnerKey.length > 0) return self.runnerFocusOwnerKey;
    NSString* sceneID = self.view.window.windowScene.session.persistentIdentifier;
    if (sceneID.length > 0) {
        self.runnerFocusOwnerKey = [@"desktop.scene." stringByAppendingString:sceneID];
    } else {
        self.runnerFocusOwnerKey = [@"desktop.controller." stringByAppendingString:NSUUID.UUID.UUIDString.lowercaseString];
    }
    return self.runnerFocusOwnerKey;
}

- (void)dealloc {
    NSString* owner = self.runnerFocusOwnerKey;
    if (owner.length > 0) {
        [MOSAICRunnerResourceManager.sharedManager noteFocusForGuestController:nil ownerKey:owner];
    }
}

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
    [MOSAICRunnerResourceManager.sharedManager
        noteFocusForGuestController:controller ownerKey:[self mosaicRunnerFocusOwnerKey]];

    MosaicDesktopFocusedGuestHandler handler = self.focusedGuestDidChangeHandler;
    if (handler != nil) handler(controller, normalizedEntryID);
}

- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller {
    [super createGuestWindowForEntry:entry controller:controller];
    MosaicDesktopWindowView* window = [self guestWindowForEntryID:entry.entryID];
    if (window == nil || controller == nil) return;

    // Global resource accounting is installed by MosaicEmbeddedGuestController.
    // The scene owns only terminal presentation cleanup and scene-local focus.
    __weak __typeof__(self) weakSelf = self;
    __weak MosaicGuestConsoleController* weakController = controller;
    __weak MosaicDesktopWindowView* weakWindow = window;
    NSString* entryID = [entry.entryID copy];

    controller.terminationHandler = ^(MOSAICGuestLaunchResult* terminal) {
        (void)terminal;
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        MosaicDesktopWindowView* liveWindow = weakWindow;
        if (self == nil || liveController == nil || liveWindow == nil) return;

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

    BOOL accepted = [guest requestGuestProcessTerminationWithReason:
        @"Chiusura dell'applicazione richiesta dall'utente."];
    if (accepted) {
        [super desktopWindowDidRequestMinimize:window];
    } else {
        [super desktopWindowDidRequestClose:window];
    }
    if (guest == self.sceneFocusedGuestController) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

@end

NS_ASSUME_NONNULL_END
