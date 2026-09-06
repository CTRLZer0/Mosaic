/*
 * Mosaic — desktop guest/window lifecycle coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: identity-safe guest destruction, deterministic desktop focus handoff,
 *         and Space-aware window activation.
 * Changelog:
 * - 2026-08-29: centralize guest teardown and prevent stale-generation cleanup.
 * - 2026-08-29: make focus explicit across minimize, background taps and Spaces.
 * - 2026-08-29: disable a window before detaching its controller hierarchy.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicDesktopController+GuestLifecycle.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicDiagnosticsManager.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicWorkspaceCoordinator.h"

#import <objc/runtime.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicDesktopFocusedWindowKey = &kMosaicDesktopFocusedWindowKey;
static const void* kMosaicDesktopWindowClosingKey = &kMosaicDesktopWindowClosingKey;

@interface MosaicDesktopController (GuestLifecyclePrivateAccess)
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* guestWindows;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MosaicGuestConsoleController*>* guestControllers;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSValue*>* restoreFrames;
@property(nonatomic, strong) MosaicDesktopDockView* dockView;
@property(nonatomic, strong) UILabel* activeContextLabel;
- (void)createGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                       controller:(MosaicGuestConsoleController*)controller;
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)backgroundTapped:(UITapGestureRecognizer*)gesture;
- (nullable MOSAICLibraryEntry*)entryForID:(NSString*)entryID;
// Implemented by the experience layer when present.
- (void)persistDesktopSession;
- (void)setGuestMenuItems:(NSArray<NSDictionary*>*)items
                controller:(MosaicGuestConsoleController* _Nullable)controller;
// Implemented by the scene-owned experience when present.
- (void)publishFocusedGuest:(MosaicGuestConsoleController* _Nullable)controller
                    entryID:(NSString* _Nullable)entryID;
@end

@interface MosaicWorkspaceCoordinator (GuestLifecyclePrivateAccess)
@property(nonatomic, weak) UIViewController* hostController;
- (NSArray<MosaicDesktopWindowView*>*)desktopWindows;
- (NSString*)identifierForSpaceIndex:(NSInteger)index;
- (void)applyCurrentSpaceVisibility;
@end

@interface MosaicDesktopWindowView (MosaicLifecycleState)
- (BOOL)mosaic_lifecycleIsClosing;
- (void)mosaic_lifecycleSetFocused:(BOOL)focused;
- (void)mosaic_lifecyclePrepareForRemoval;
@end

@implementation MosaicDesktopWindowView (MosaicLifecycleState)

- (BOOL)mosaic_lifecycleIsClosing {
    return [objc_getAssociatedObject(self, kMosaicDesktopWindowClosingKey) boolValue];
}

- (void)mosaic_lifecycleSetFocused:(BOOL)focused {
    if (focused && self.mosaic_lifecycleIsClosing) return;

    self.layer.shadowOpacity = focused ? 0.34f : 0.14f;
    self.layer.shadowRadius = focused ? 28.0 : 18.0;
    self.layer.shadowOffset = focused ? CGSizeMake(0.0, 15.0) : CGSizeMake(0.0, 9.0);
    self.titleLabel.textColor = focused ? UIColor.labelColor : UIColor.secondaryLabelColor;
    self.accessibilityValue = focused ? MOSAICL(@"desktop.window.active") : nil;
}

- (void)mosaic_lifecyclePrepareForRemoval {
    if (self.mosaic_lifecycleIsClosing) return;
    objc_setAssociatedObject(self, kMosaicDesktopWindowClosingKey, @YES,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    // Stop new gestures/actions before child controllers are detached. This is
    // particularly important when termination and a pointer/touch event land in
    // the same run-loop turn.
    self.userInteractionEnabled = NO;
    self.delegate = nil;
    [self mosaic_lifecycleSetFocused:NO];
    [self.layer removeAllAnimations];
    [self.contentView.layer removeAllAnimations];
    for (UIGestureRecognizer* recognizer in self.gestureRecognizers.copy) {
        recognizer.enabled = NO;
    }
}

@end

static MosaicDesktopWindowView* _Nullable MOSAICFocusedDesktopWindow(
    MosaicDesktopController* controller) {
    id value = objc_getAssociatedObject(controller, kMosaicDesktopFocusedWindowKey);
    return [value isKindOfClass:MosaicDesktopWindowView.class]
        ? (MosaicDesktopWindowView*)value : nil;
}

static void MOSAICSetFocusedDesktopWindow(MosaicDesktopController* controller,
                                          MosaicDesktopWindowView* _Nullable window) {
    // The desktop already owns live windows through its view hierarchy. A
    // retained associated reference is intentional and is always cleared before
    // destruction, avoiding unsafe zeroing/assign pointers during animations.
    objc_setAssociatedObject(controller, kMosaicDesktopFocusedWindowKey, window,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static BOOL MOSAICWindowCanReceiveDesktopFocus(MosaicDesktopController* controller,
                                                MosaicDesktopWindowView* window) {
    if (window == nil || window == (id)kCFNull) return NO;
    if (window.superview != controller.view) return NO;
    if (window.hidden || window.alpha <= 0.01 || window.isMinimized) return NO;
    if (window.mosaic_lifecycleIsClosing) return NO;
    return YES;
}

static NSString* MOSAICWindowDiagnosticName(MosaicDesktopWindowView* window) {
    if (window.representedEntryID.length > 0) {
        return [NSString stringWithFormat:@"%@ [%@]",
                window.titleLabel.text ?: @"Guest", window.representedEntryID];
    }
    return window.titleLabel.text.length > 0
        ? window.titleLabel.text
        : (window.windowIdentifier.length > 0 ? window.windowIdentifier : @"Window");
}

@interface MosaicDesktopController (MosaicWindowLifecycleInterpose)
- (void)mosaic_lifecycleCreateGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                                        controller:(MosaicGuestConsoleController*)controller;
- (void)mosaic_lifecycleDesktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)mosaic_lifecycleDesktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)mosaic_lifecycleBackgroundTapped:(UITapGestureRecognizer*)gesture;
- (nullable MosaicDesktopWindowView*)mosaic_lifecycleFocusedWindow;
- (void)mosaic_lifecycleClearFocus;
- (void)mosaic_lifecycleFocusFrontmostWindowExcluding:(MosaicDesktopWindowView* _Nullable)excluded;
@end

@implementation MosaicDesktopController (MosaicWindowLifecycleInterpose)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSArray<NSArray<NSString*>*>* pairs = @[
            @[ NSStringFromSelector(@selector(createGuestWindowForEntry:controller:)),
               NSStringFromSelector(@selector(mosaic_lifecycleCreateGuestWindowForEntry:controller:)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestFocus:)),
               NSStringFromSelector(@selector(mosaic_lifecycleDesktopWindowDidRequestFocus:)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestMinimize:)),
               NSStringFromSelector(@selector(mosaic_lifecycleDesktopWindowDidRequestMinimize:)) ],
            @[ NSStringFromSelector(@selector(backgroundTapped:)),
               NSStringFromSelector(@selector(mosaic_lifecycleBackgroundTapped:)) ],
        ];
        for (NSArray<NSString*>* pair in pairs) {
            Method original = class_getInstanceMethod(self, NSSelectorFromString(pair[0]));
            Method replacement = class_getInstanceMethod(self, NSSelectorFromString(pair[1]));
            if (original != NULL && replacement != NULL) {
                method_exchangeImplementations(original, replacement);
            }
        }
    });
}

- (nullable MosaicDesktopWindowView*)mosaic_lifecycleFocusedWindow {
    return MOSAICFocusedDesktopWindow(self);
}

- (void)mosaic_lifecyclePropagateNoGuestFocus {
    if ([self respondsToSelector:@selector(setGuestMenuItems:controller:)]) {
        [self setGuestMenuItems:@[] controller:nil];
    }
    if ([self respondsToSelector:@selector(publishFocusedGuest:entryID:)]) {
        [self publishFocusedGuest:nil entryID:nil];
    }
}

- (void)mosaic_lifecycleClearFocus {
    MosaicDesktopWindowView* previous = MOSAICFocusedDesktopWindow(self);
    if (previous != nil) [previous mosaic_lifecycleSetFocused:NO];
    MOSAICSetFocusedDesktopWindow(self, nil);
    self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    [self mosaic_lifecyclePropagateNoGuestFocus];

    if (previous != nil) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"Focus desktop rilasciato: %@",
             MOSAICWindowDiagnosticName(previous)]];
    }
}

- (void)mosaic_lifecycleFocusFrontmostWindowExcluding:(MosaicDesktopWindowView* _Nullable)excluded {
    for (UIView* candidateView in self.view.subviews.reverseObjectEnumerator) {
        if (![candidateView isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* candidate = (MosaicDesktopWindowView*)candidateView;
        if (candidate == excluded || !MOSAICWindowCanReceiveDesktopFocus(self, candidate)) continue;
        [self desktopWindowDidRequestFocus:candidate];
        return;
    }
    [self mosaic_lifecycleClearFocus];
}

- (void)mosaic_lifecycleDesktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window {
    if (!MOSAICWindowCanReceiveDesktopFocus(self, window)) return;

    MosaicDesktopWindowView* previous = MOSAICFocusedDesktopWindow(self);
    [self mosaic_lifecycleDesktopWindowDidRequestFocus:window];

    if (previous != window) {
        [previous mosaic_lifecycleSetFocused:NO];
        MOSAICSetFocusedDesktopWindow(self, window);
        [window mosaic_lifecycleSetFocused:YES];
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"Focus desktop: %@ → %@",
             previous != nil ? MOSAICWindowDiagnosticName(previous) : @"Desktop",
             MOSAICWindowDiagnosticName(window)]];
    } else {
        [window mosaic_lifecycleSetFocused:YES];
    }
}

- (void)mosaic_lifecycleDesktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window {
    BOOL wasFocused = MOSAICFocusedDesktopWindow(self) == window;
    [self mosaic_lifecycleDesktopWindowDidRequestMinimize:window];

    if (wasFocused) {
        [window mosaic_lifecycleSetFocused:NO];
        MOSAICSetFocusedDesktopWindow(self, nil);
        [self mosaic_lifecycleFocusFrontmostWindowExcluding:window];
    }

    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Finestra ridotta: %@", MOSAICWindowDiagnosticName(window)]];
}

- (void)mosaic_lifecycleBackgroundTapped:(UITapGestureRecognizer*)gesture {
    [self mosaic_lifecycleBackgroundTapped:gesture];
    if (gesture.state == UIGestureRecognizerStateEnded) {
        [self mosaic_lifecycleClearFocus];
    }
}

- (void)mosaic_lifecycleCreateGuestWindowForEntry:(MOSAICLibraryEntry*)entry
                                        controller:(MosaicGuestConsoleController*)controller {
    [self mosaic_lifecycleCreateGuestWindowForEntry:entry controller:controller];
    if (entry.entryID.length == 0 || controller == nil) return;

    MosaicDesktopWindowView* window = self.guestWindows[entry.entryID];
    void (^baseCompletion)(MOSAICGuestLaunchResult*) = [controller.completionHandler copy];
    if (window == nil || baseCompletion == nil) return;

    // The original desktop completion predates isolated generations and removes
    // dictionary entries by key alone. Wrap it so a late terminal result from an
    // older generation can never remove a newer window/controller pair.
    __weak __typeof__(self) weakSelf = self;
    __weak MosaicGuestConsoleController* weakController = controller;
    __weak MosaicDesktopWindowView* weakWindow = window;
    MOSAICLibraryEntry* capturedEntry = entry;
    NSString* entryID = [entry.entryID copy];
    controller.completionHandler = ^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* liveController = weakController;
        MosaicDesktopWindowView* liveWindow = weakWindow;

        if (result.remainsRunning) {
            baseCompletion(result);
            return;
        }
        if (self == nil || liveController == nil || liveWindow == nil) return;

        [MOSAICLibraryManager.sharedManager markLaunched:capturedEntry duration:result.duration];
        [self mosaicRemoveTerminalGuestForEntryID:entryID
                                           window:liveWindow
                                       controller:liveController];
    };
}

@end

@implementation MosaicDesktopController (GuestLifecycle)

- (void)mosaicRemoveTerminalGuestForEntryID:(NSString*)entryID
                                      window:(MosaicDesktopWindowView*)window
                                  controller:(MosaicGuestConsoleController*)controller {
    if (entryID.length == 0 || window == nil || controller == nil) return;
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self != nil) {
                [self mosaicRemoveTerminalGuestForEntryID:entryID
                                                   window:window
                                               controller:controller];
            }
        });
        return;
    }

    // Terminal callbacks can arrive well after a newer generation was launched.
    // Both identities must still match before touching presentation state.
    if (self.guestWindows[entryID] != window ||
        self.guestControllers[entryID] != controller) {
        return;
    }

    BOOL wasFocused = MOSAICFocusedDesktopWindow(self) == window;
    NSString* diagnosticName = MOSAICWindowDiagnosticName(window);
    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Distruzione finestra iniziata: %@", diagnosticName]];

    [window mosaic_lifecyclePrepareForRemoval];
    controller.outputHandler = nil;
    controller.completionHandler = nil;
    controller.terminationHandler = nil;

    // Remove authoritative registry references first. Any re-entrant launch or
    // Dock action from this point onward sees the guest as gone, never half alive.
    [self.guestControllers removeObjectForKey:entryID];
    [self.guestWindows removeObjectForKey:entryID];
    if (window.windowIdentifier.length > 0) {
        [self.restoreFrames removeObjectForKey:window.windowIdentifier];
    }
    [self.dockView setApplicationState:MOSAICDockApplicationStateIdle forEntryID:entryID];

    if (controller.parentViewController == self) {
        [controller willMoveToParentViewController:nil];
    }
    [controller.view.layer removeAllAnimations];
    [controller.view removeFromSuperview];
    if (controller.parentViewController != nil) {
        [controller removeFromParentViewController];
    }
    [window removeFromSuperview];

    if (wasFocused) {
        MOSAICSetFocusedDesktopWindow(self, nil);
        [self mosaic_lifecycleFocusFrontmostWindowExcluding:window];
    } else if (MOSAICFocusedDesktopWindow(self) == nil) {
        self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    }

    // Experience subclasses persist both the live-window journal and the list
    // of restorable guest entries. Calling through the hook after removal also
    // deletes stale geometry for the destroyed window.
    if ([self respondsToSelector:@selector(persistDesktopSession)]) {
        [self persistDesktopSession];
    }

    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Distruzione finestra completata: %@", diagnosticName]];
}

@end

@interface MosaicWorkspaceCoordinator (MosaicWindowFocusInterpose)
- (void)mosaic_lifecycleApplyCurrentSpaceVisibility;
@end

@implementation MosaicWorkspaceCoordinator (MosaicWindowFocusInterpose)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(applyCurrentSpaceVisibility));
        Method replacement = class_getInstanceMethod(self,
            @selector(mosaic_lifecycleApplyCurrentSpaceVisibility));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (void)mosaic_lifecycleApplyCurrentSpaceVisibility {
    [self mosaic_lifecycleApplyCurrentSpaceVisibility];

    NSString* current = [self identifierForSpaceIndex:self.currentSpaceIndex];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        window.workspaceHidden = ![window.spaceIdentifier isEqualToString:current];
    }

    MosaicDesktopController* host = [self.hostController isKindOfClass:MosaicDesktopController.class]
        ? (MosaicDesktopController*)self.hostController : nil;
    if (host == nil) return;

    MosaicDesktopWindowView* focused = [host mosaic_lifecycleFocusedWindow];
    BOOL focusStillValid = focused != nil &&
        [focused.spaceIdentifier isEqualToString:current] &&
        MOSAICWindowCanReceiveDesktopFocus(host, focused);
    if (!focusStillValid) {
        [host mosaic_lifecycleFocusFrontmostWindowExcluding:nil];
    }
}

@end

NS_ASSUME_NONNULL_END
