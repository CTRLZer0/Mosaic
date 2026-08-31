/*
 * Mosaic — native-feeling desktop fullscreen Spaces.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: turns the green traffic-light action into a dedicated fullscreen
 *         Space for guest and Mosaic system windows, hides desktop chrome while
 *         that Space is active, and restores the originating desktop cleanly.
 * Changelog:
 * - 2026-08-29: add full-display presentation, Space slide transitions and
 *               non-guest fullscreen Space ownership.
 * - 2026-08-29: expose touch-sized fullscreen chrome reveal for three-finger
 *               downward gestures.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicFullscreenGestureCoordinator.h"
#import "MosaicWorkspaceCoordinator.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicWorkspaceDidChangeSpaceNotification =
    @"dev.mosaic.workspace.did-change-space";
static NSString* const kMosaicReduceMotionKey = @"MOSAICReduceMotion";
static const void* kMosaicSystemFullscreenReturnSpacesKey =
    &kMosaicSystemFullscreenReturnSpacesKey;

static id _Nullable MOSAICSceneSafeValueForKey(id object, NSString* key) {
    @try {
        return [object valueForKey:key];
    } @catch (__unused NSException* exception) {
        return nil;
    }
}

static CGRect MOSAICFullscreenFrameForView(UIView* view) {
    if (view == nil || CGRectIsEmpty(view.bounds)) return CGRectZero;
    // Never place Mosaic's synthetic title bar underneath iPadOS status
    // chrome. This keeps the reveal/tap target below the native clock,
    // Wi-Fi and battery indicators while preserving the full safe display.
    return UIEdgeInsetsInsetRect(view.bounds, view.safeAreaInsets);
}

@interface MosaicDesktopWindowView (MosaicNativeFullscreenPresentation)
- (void)mosaic_setFullscreenPresentation:(BOOL)fullscreen;
- (void)mosaic_revealFullscreenChromeForTouch;
@end

@interface MosaicSceneDesktopExperienceController (NativeFullscreenPrivate)
- (void)mosaic_nativeViewDidLoad;
- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window;
- (void)mosaic_nativeDesktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window;
- (void)mosaic_nativeDesktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)mosaic_nativeDesktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
@end

@implementation MosaicSceneDesktopExperienceController (NativeFullscreen)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSArray<NSArray<NSString*>*>* pairs = @[
            @[ NSStringFromSelector(@selector(viewDidLoad)),
               NSStringFromSelector(@selector(mosaic_nativeViewDidLoad)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestToggleZoom:)),
               NSStringFromSelector(@selector(mosaic_nativeDesktopWindowDidRequestToggleZoom:)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestMinimize:)),
               NSStringFromSelector(@selector(mosaic_nativeDesktopWindowDidRequestMinimize:)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestClose:)),
               NSStringFromSelector(@selector(mosaic_nativeDesktopWindowDidRequestClose:)) ],
        ];
        for (NSArray<NSString*>* pair in pairs) {
            SEL originalSelector = NSSelectorFromString(pair[0]);
            SEL replacementSelector = NSSelectorFromString(pair[1]);
            Method original = class_getInstanceMethod(self, originalSelector);
            Method replacement = class_getInstanceMethod(self, replacementSelector);
            if (original != NULL && replacement != NULL) {
                method_exchangeImplementations(original, replacement);
            }
        }
    });
}

- (MosaicWorkspaceCoordinator*)mosaic_workspaceCoordinator {
    id coordinator = MOSAICSceneSafeValueForKey(self, @"workspaceCoordinator");
    return [coordinator isKindOfClass:MosaicWorkspaceCoordinator.class]
        ? coordinator : nil;
}

- (NSMutableDictionary<NSString*, NSNumber*>*)mosaic_systemFullscreenReturnSpaces {
    NSMutableDictionary* dictionary = objc_getAssociatedObject(
        self, kMosaicSystemFullscreenReturnSpacesKey);
    if (dictionary == nil) {
        dictionary = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, kMosaicSystemFullscreenReturnSpacesKey,
                                 dictionary, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return dictionary;
}

- (NSMutableDictionary<NSString*, NSNumber*>*)mosaic_guestFullscreenReturnSpaces {
    id dictionary = MOSAICSceneSafeValueForKey(self, @"fullscreenReturnSpaces");
    return [dictionary isKindOfClass:NSMutableDictionary.class] ? dictionary : nil;
}

- (NSString*)mosaic_windowKey:(MosaicDesktopWindowView*)window {
    if (window.windowIdentifier.length > 0) return window.windowIdentifier;
    if (window.representedEntryID.length > 0) return window.representedEntryID;
    return [NSString stringWithFormat:@"window.%p", window];
}

- (NSInteger)mosaic_spaceIndexForWindow:(MosaicDesktopWindowView*)window {
    NSArray<NSString*>* components = [window.spaceIdentifier componentsSeparatedByString:@"."];
    if (components.count == 2) return components.lastObject.integerValue;
    return [self mosaic_workspaceCoordinator].currentSpaceIndex;
}

- (BOOL)mosaic_hasDedicatedFullscreenSpaceForWindow:(MosaicDesktopWindowView*)window {
    NSString* key = [self mosaic_windowKey:window];
    if ([self mosaic_systemFullscreenReturnSpaces][key] != nil) return YES;
    return [self mosaic_guestFullscreenReturnSpaces][key] != nil;
}

- (void)mosaic_nativeViewDidLoad {
    [self mosaic_nativeViewDidLoad];
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace != nil) {
        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(mosaic_workspaceDidChangeSpace:)
                                                   name:kMosaicWorkspaceDidChangeSpaceNotification
                                                 object:workspace];
    }
    [self mosaic_updateChromeForCurrentSpace];
}

// MosaicSceneDesktopExperienceController inherits the desktop layout pass. A
// category method on the subclass cleanly extends that inherited behavior;
// swizzling an inherited UIKit callback would risk mutating the superclass's
// method table for every desktop presenter.
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return;
    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if (![window.spaceIdentifier isEqualToString:currentID] ||
            !window.isZoomed || ![self mosaic_hasDedicatedFullscreenSpaceForWindow:window]) {
            continue;
        }
        [window mosaic_setFullscreenPresentation:YES];
        window.frame = MOSAICFullscreenFrameForView(self.view);
    }
}

- (void)mosaic_workspaceDidChangeSpace:(NSNotification*)notification {
    (void)notification;
    [self mosaic_updateChromeForCurrentSpace];
}

- (void)mosaic_updateChromeForCurrentSpace {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return;
    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    BOOL dedicatedFullscreen = NO;
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if ([window.spaceIdentifier isEqualToString:currentID] &&
            window.isZoomed && !window.isMinimized &&
            [self mosaic_hasDedicatedFullscreenSpaceForWindow:window]) {
            dedicatedFullscreen = YES;
            break;
        }
    }

    UIView* menuBar = MOSAICSceneSafeValueForKey(self, @"menuBar");
    UIView* dockView = MOSAICSceneSafeValueForKey(self, @"dockView");
    UIView* guestMenuStrip = MOSAICSceneSafeValueForKey(self, @"guestMenuStrip");
    UIStackView* guestMenuStack = MOSAICSceneSafeValueForKey(self, @"guestMenuStack");

    if ([menuBar isKindOfClass:UIView.class]) menuBar.hidden = dedicatedFullscreen;
    if ([dockView isKindOfClass:UIView.class]) dockView.hidden = dedicatedFullscreen;
    if ([guestMenuStrip isKindOfClass:UIView.class]) {
        if (dedicatedFullscreen) {
            guestMenuStrip.hidden = YES;
        } else {
            BOOL hasGuestMenus = [guestMenuStack isKindOfClass:UIStackView.class] &&
                                 guestMenuStack.arrangedSubviews.count > 0;
            guestMenuStrip.hidden = !hasGuestMenus;
            if (hasGuestMenus) guestMenuStrip.alpha = 1.0;
        }
    }
}

- (BOOL)mosaic_revealFullscreenChromeForTouch {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return NO;

    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if (![window.spaceIdentifier isEqualToString:currentID] ||
            !window.isZoomed || window.isMinimized ||
            ![self mosaic_hasDedicatedFullscreenSpaceForWindow:window]) {
            continue;
        }
        [window mosaic_revealFullscreenChromeForTouch];
        return YES;
    }
    return NO;
}

- (UIView*)mosaic_snapshotForSpaceTransition {
    if ([NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey] ||
        CGRectIsEmpty(self.view.bounds)) {
        return nil;
    }
    UIView* snapshot = [self.view snapshotViewAfterScreenUpdates:NO];
    snapshot.frame = self.view.bounds;
    return snapshot;
}

- (void)mosaic_animateFromSnapshot:(UIView* _Nullable)fromSnapshot
                         direction:(NSInteger)direction {
    if (fromSnapshot == nil ||
        [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey] ||
        CGRectIsEmpty(self.view.bounds)) {
        return;
    }
    [self.view layoutIfNeeded];
    UIView* toSnapshot = [self.view snapshotViewAfterScreenUpdates:YES];
    if (toSnapshot == nil) return;

    CGRect bounds = self.view.bounds;
    CGFloat width = MAX(CGRectGetWidth(bounds), 1.0);
    CGFloat sign = direction >= 0 ? 1.0 : -1.0;
    UIView* overlay = [[UIView alloc] initWithFrame:bounds];
    overlay.userInteractionEnabled = NO;
    overlay.clipsToBounds = YES;
    fromSnapshot.frame = bounds;
    toSnapshot.frame = CGRectOffset(bounds, sign * width, 0.0);
    [overlay addSubview:fromSnapshot];
    [overlay addSubview:toSnapshot];
    [self.view addSubview:overlay];

    [UIView animateWithDuration:0.32
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionCurveEaseInOut
                     animations:^{
        fromSnapshot.frame = CGRectOffset(bounds, -sign * width, 0.0);
        toSnapshot.frame = bounds;
    } completion:^(BOOL finished) {
        (void)finished;
        [overlay removeFromSuperview];
    }];
}

- (void)mosaic_nativeDesktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window {
    if (window == nil) return;
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) {
        [self mosaic_nativeDesktopWindowDidRequestToggleZoom:window];
        return;
    }

    BOOL entering = !window.isZoomed;
    BOOL isGuest = window.representedEntryID.length > 0;
    NSInteger originSpace = workspace.currentSpaceIndex;
    NSInteger previousCount = workspace.spaceCount;
    UIView* fromSnapshot = [self mosaic_snapshotForSpaceTransition];

    // Guest windows already create/remove their dedicated Space in the scene's
    // original implementation. System windows still use the same base zoom
    // path, and are promoted to a dedicated Space below.
    [self mosaic_nativeDesktopWindowDidRequestToggleZoom:window];

    NSString* key = [self mosaic_windowKey:window];
    if (entering) {
        BOOL dedicated = workspace.spaceCount > previousCount &&
                         workspace.currentSpaceIndex != originSpace;
        if (!isGuest && !dedicated) {
            previousCount = workspace.spaceCount;
            [workspace addSpace];
            if (workspace.spaceCount > previousCount) {
                [self mosaic_systemFullscreenReturnSpaces][key] = @(originSpace);
                [workspace moveWindow:window toSpaceIndex:workspace.currentSpaceIndex];
                dedicated = YES;
            }
        }

        if (dedicated) {
            [window mosaic_setFullscreenPresentation:YES];
            window.frame = MOSAICFullscreenFrameForView(self.view);
            [workspace applyCurrentSpaceVisibility];
            [workspace persistWindowState];
            [self mosaic_updateChromeForCurrentSpace];
            [self mosaic_animateFromSnapshot:fromSnapshot direction:1];
        }
        return;
    }

    NSNumber* systemReturn = [self mosaic_systemFullscreenReturnSpaces][key];
    if (!isGuest && systemReturn != nil && workspace.spaceCount > 1) {
        NSInteger fullscreenSpace = [self mosaic_spaceIndexForWindow:window];
        NSInteger returnSpace = MIN(MAX(systemReturn.integerValue, 0), workspace.spaceCount - 1);
        [workspace removeSpaceAtIndex:fullscreenSpace preferredDestinationIndex:returnSpace];
        [[self mosaic_systemFullscreenReturnSpaces] removeObjectForKey:key];
    }

    [window mosaic_setFullscreenPresentation:NO];
    [workspace persistWindowState];
    [self mosaic_updateChromeForCurrentSpace];
    [self mosaic_animateFromSnapshot:fromSnapshot direction:-1];
}

- (void)mosaic_nativeDesktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window {
    if (window != nil && window.isZoomed &&
        [self mosaic_hasDedicatedFullscreenSpaceForWindow:window]) {
        [self desktopWindowDidRequestToggleZoom:window];
    }
    [self mosaic_nativeDesktopWindowDidRequestMinimize:window];
}

- (void)mosaic_nativeDesktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    if (window != nil && window.isZoomed &&
        [self mosaic_hasDedicatedFullscreenSpaceForWindow:window]) {
        [self desktopWindowDidRequestToggleZoom:window];
    }
    [self mosaic_nativeDesktopWindowDidRequestClose:window];
}

@end

NS_ASSUME_NONNULL_END
