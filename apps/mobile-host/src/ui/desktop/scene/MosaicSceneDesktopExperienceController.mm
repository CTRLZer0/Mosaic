/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus, dedicated fullscreen Spaces and authoritative
 *         terminal presentation cleanup.
 * Changelog:
 * - 2026-08-29: fall back safely when the workspace has reached its Space limit.
 * - 2026-08-29: remove dedicated fullscreen Spaces on both zoom exit and process termination.
 * - 2026-08-29: move fullscreen guests into dedicated Spaces and page them with three fingers.
 * - 2026-08-29: add Dock reopen/minimize/terminate lifecycle routing.
 * - 2026-08-29: bind LRU protection to an exact desktop scene owner.
 * - 2026-08-29: remove duplicate launch accounting wrapper from scene presentation.
 * - 2026-08-29: make Close request exact process termination instead of presentation-only minimize.
 * - 2026-08-29: centralize launch/termination resource accounting in the embedded guest controller.
 * - 2026-08-29: bind focus to adaptive runner resource policy.
 * - 2026-08-29: initial concurrent-scene focus/lifecycle ownership.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopController+GuestLifecycle.h"
#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicFullscreenGestureCoordinator.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicGuestConsoleController+Lifecycle.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerResourceManager.h"
#import "MosaicWorkspaceCoordinator.h"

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
- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
- (void)desktopDock:(MosaicDesktopDockView*)dock
   didActivateEntry:(MOSAICLibraryEntry*)entry;
@end

@interface MosaicDesktopExperienceController (MosaicSceneLifecycleHooks)
@property(nonatomic, weak, nullable, readonly) MosaicGuestConsoleController* activeMenuGuestController;
@property(nonatomic, strong, readonly) MosaicWorkspaceCoordinator* workspaceCoordinator;
@property(nonatomic, strong, readonly) MosaicFullscreenGestureCoordinator* fullscreenGestureCoordinator;
- (nullable MosaicDesktopWindowView*)guestWindowForEntryID:(NSString*)entryID;
- (nullable MosaicGuestConsoleController*)guestControllerForWindow:(MosaicDesktopWindowView*)window;
- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(MosaicGuestConsoleController* _Nullable)controller;
- (void)persistDesktopSession;
@end

@interface MosaicSceneDesktopExperienceController (NativeFullscreenTouchReveal)
- (BOOL)mosaic_revealFullscreenChromeForTouch;
@end

@interface MosaicSceneDesktopExperienceController ()
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* sceneFocusedGuestController;
@property(nonatomic, copy, nullable) NSString* sceneFocusedEntryID;
@property(nonatomic, copy, nullable) NSString* runnerFocusOwnerKey;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* fullscreenReturnSpaces;
@end

@implementation MosaicSceneDesktopExperienceController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.fullscreenReturnSpaces = [NSMutableDictionary dictionary];

    // Three-finger paging remains available, but the coordinator clamps at
    // the first/last desktop so swiping can never wrap or create a Space.
    __weak __typeof__(self) weakSelf = self;
    self.fullscreenGestureCoordinator.horizontalGestureHandler = ^(NSInteger direction) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        if (direction == 0) return;
        [self.workspaceCoordinator cycleSpaceByOffset:direction];
    };

    // A downward three-finger gesture normally maps to Show Desktop. When a
    // dedicated fullscreen window owns the current Space, let the scene use
    // that gesture to reveal its enlarged, touch-friendly toolbar instead.
    self.fullscreenGestureCoordinator.verticalGestureHandler = ^(NSInteger direction) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        if (direction > 0) {
            [self.workspaceCoordinator presentMissionControl];
        } else if (![self mosaic_revealFullscreenChromeForTouch]) {
            [self.workspaceCoordinator showDesktop];
        }
    };
}

- (NSInteger)mosaic_spaceIndexForWindow:(MosaicDesktopWindowView*)window {
    NSArray<NSString*>* components = [window.spaceIdentifier componentsSeparatedByString:@"."];
    return components.count == 2 ? components.lastObject.integerValue
                                 : self.workspaceCoordinator.currentSpaceIndex;
}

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

        NSString* windowKey = liveWindow.windowIdentifier.length > 0
            ? liveWindow.windowIdentifier : liveWindow.representedEntryID;
        NSNumber* returnNumber = self.fullscreenReturnSpaces[windowKey];
        if (returnNumber != nil && self.workspaceCoordinator.spaceCount > 1) {
            NSInteger fullscreenSpace = [self mosaic_spaceIndexForWindow:liveWindow];
            NSInteger returnSpace = MIN(MAX(returnNumber.integerValue, 0),
                                        self.workspaceCoordinator.spaceCount - 1);
            [self.workspaceCoordinator removeSpaceAtIndex:fullscreenSpace
                                 preferredDestinationIndex:returnSpace];
        }
        [self.fullscreenReturnSpaces removeObjectForKey:windowKey ?: @""];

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

- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window {
    BOOL guestWindow = window.representedEntryID.length > 0;
    BOOL enteringFullscreen = guestWindow && !window.isZoomed;
    NSInteger originSpace = self.workspaceCoordinator.currentSpaceIndex;

    [super desktopWindowDidRequestToggleZoom:window];
    if (!guestWindow) return;

    NSString* windowKey = window.windowIdentifier.length > 0
        ? window.windowIdentifier : window.representedEntryID;
    if (enteringFullscreen) {
        NSInteger previousCount = self.workspaceCoordinator.spaceCount;
        self.fullscreenReturnSpaces[windowKey] = @(originSpace);
        [self.workspaceCoordinator addSpace];
        if (self.workspaceCoordinator.spaceCount == previousCount) {
            // Space capacity is exhausted. Keep the normal zoomed presentation
            // in-place, but do not record it as a dedicated Space or tear down
            // an unrelated desktop when the user restores the window.
            [self.fullscreenReturnSpaces removeObjectForKey:windowKey];
            return;
        }
        [self.workspaceCoordinator moveWindow:window
                                  toSpaceIndex:self.workspaceCoordinator.currentSpaceIndex];
        [self.workspaceCoordinator applyCurrentSpaceVisibility];
        [super desktopWindowDidRequestFocus:window];
        return;
    }

    NSNumber* returnNumber = self.fullscreenReturnSpaces[windowKey];
    if (returnNumber == nil || self.workspaceCoordinator.spaceCount <= 1) return;

    NSInteger fullscreenSpace = [self mosaic_spaceIndexForWindow:window];
    NSInteger returnSpace = MIN(MAX(returnNumber.integerValue, 0),
                                self.workspaceCoordinator.spaceCount - 1);
    [self.workspaceCoordinator removeSpaceAtIndex:fullscreenSpace
                         preferredDestinationIndex:returnSpace];
    [self.fullscreenReturnSpaces removeObjectForKey:windowKey];
    [super desktopWindowDidRequestFocus:window];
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

#pragma mark - Dock lifecycle routing

- (void)desktopDock:(MosaicDesktopDockView*)dock didActivateEntry:(MOSAICLibraryEntry*)entry {
    MosaicDesktopWindowView* existing = self.guestWindows[entry.entryID];
    if (existing != nil) {
        NSInteger targetSpace = [self mosaic_spaceIndexForWindow:existing];
        if (targetSpace >= 0 && targetSpace < self.workspaceCoordinator.spaceCount) {
            NSInteger offset = targetSpace - self.workspaceCoordinator.currentSpaceIndex;
            if (offset != 0) [self.workspaceCoordinator cycleSpaceByOffset:offset];
        }
    }
    [super desktopDock:dock didActivateEntry:entry];
}

- (void)desktopDock:(MosaicDesktopDockView*)dock
 didRequestMinimizeEntry:(MOSAICLibraryEntry*)entry {
    (void)dock;
    MosaicDesktopWindowView* window = self.guestWindows[entry.entryID];
    if (window != nil) [self desktopWindowDidRequestMinimize:window];
}

- (void)desktopDock:(MosaicDesktopDockView*)dock
 didRequestTerminateEntry:(MOSAICLibraryEntry*)entry {
    (void)dock;
    MosaicDesktopWindowView* window = self.guestWindows[entry.entryID];
    if (window != nil) [self desktopWindowDidRequestClose:window];
}

@end

NS_ASSUME_NONNULL_END
