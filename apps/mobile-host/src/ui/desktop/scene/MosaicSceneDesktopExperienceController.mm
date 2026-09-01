/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus, native fullscreen presentation and
 *         authoritative terminal presentation cleanup.
 * Changelog:
 * - 2026-09-01: keep desktop zoom/maximize separate from green-button fullscreen.
 * - 2026-08-31: integrate fullscreen directly into the scene controller and
 *               forbid three-finger desktop paging.
 * - 2026-08-31: keep fullscreen applications on their current desktop.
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
- (void)mosaic_installNativeFullscreenPresentation;
- (void)mosaic_layoutNativeFullscreenWindows;
- (void)mosaic_finishNativeFullscreenTransitionForWindow:(MosaicDesktopWindowView*)window
                                                 entering:(BOOL)entering
                                             initialFrame:(CGRect)initialFrame;
- (BOOL)mosaic_hasActiveNativeFullscreenWindow;
- (BOOL)mosaic_revealFullscreenChromeForTouch;
@end

@interface MosaicSceneDesktopExperienceController ()
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* sceneFocusedGuestController;
@property(nonatomic, copy, nullable) NSString* sceneFocusedEntryID;
@property(nonatomic, copy, nullable) NSString* runnerFocusOwnerKey;
@end

@implementation MosaicSceneDesktopExperienceController

- (void)viewDidLoad {
    [super viewDidLoad];
    [self mosaic_installNativeFullscreenPresentation];

    // A downward three-finger gesture normally maps to Show Desktop. When a
    // native fullscreen window is active, reveal its enlarged, touch-friendly
    // toolbar instead.
    __weak __typeof__(self) weakSelf = self;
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

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    [self mosaic_layoutNativeFullscreenWindows];
}

- (BOOL)prefersStatusBarHidden {
    return [self mosaic_hasActiveNativeFullscreenWindow] || [super prefersStatusBarHidden];
}

- (BOOL)prefersHomeIndicatorAutoHidden {
    return [self mosaic_hasActiveNativeFullscreenWindow];
}

- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures {
    return [self mosaic_hasActiveNativeFullscreenWindow] ? UIRectEdgeAll
                                                         : [super preferredScreenEdgesDeferringSystemGestures];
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
    if ([self mosaic_hasActiveNativeFullscreenWindow] && window.isZoomed) {
        [self desktopWindowDidRequestToggleFullscreen:window];
    } else if (window.isZoomed) {
        [self desktopWindowDidRequestToggleZoom:window];
    }
    MosaicGuestConsoleController* guest = [self guestControllerForWindow:window];
    [super desktopWindowDidRequestMinimize:window];
    if (guest != nil && guest == self.sceneFocusedGuestController) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

// Desktop zoom remains the base workspace operation. In particular, the
// top-edge snap path calls this selector and therefore maximizes the window in
// the current Space instead of accidentally entering fullscreen.
- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window {
    [super desktopWindowDidRequestToggleZoom:window];
}

- (void)desktopWindowDidRequestToggleFullscreen:(MosaicDesktopWindowView*)window {
    if (window == nil) return;
    BOOL entering = !window.isZoomed;
    CGRect initialFrame = window.frame;

    // The base window manager remains the single owner of the restore frame.
    // Native fullscreen is layered on top only for an explicit green-button
    // request; ordinary zoom/maximize never reaches this path.
    [super desktopWindowDidRequestToggleZoom:window];
    [self mosaic_finishNativeFullscreenTransitionForWindow:window
                                                   entering:entering
                                               initialFrame:initialFrame];
}

- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    if ([self mosaic_hasActiveNativeFullscreenWindow] && window.isZoomed) {
        [self desktopWindowDidRequestToggleFullscreen:window];
    } else if (window.isZoomed) {
        [self desktopWindowDidRequestToggleZoom:window];
    }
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