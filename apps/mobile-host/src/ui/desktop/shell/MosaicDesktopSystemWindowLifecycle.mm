/*
 * Mosaic — desktop system-window lifecycle.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative close/destruction and focus context for Mosaic-owned
 *         desktop windows.
 * Changelog:
 * - 2026-08-29: keep active desktop context synchronized for system windows.
 * - 2026-08-29: destroy Files/Terminal/Store windows instead of minimizing them.
 */
#import "MosaicDesktopController.h"

#import "MosaicLocalization.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicDiagnosticsManager.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDesktopWindowView (MosaicLifecycleInternal)
- (BOOL)mosaic_lifecycleIsClosing;
- (void)mosaic_lifecyclePrepareForRemoval;
@end

@interface MosaicDesktopController (MosaicLifecycleInternal)
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSValue*>* restoreFrames;
@property(nonatomic, strong) UILabel* activeContextLabel;
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
- (nullable MosaicDesktopWindowView*)mosaic_lifecycleFocusedWindow;
- (void)mosaic_lifecycleFocusFrontmostWindowExcluding:(MosaicDesktopWindowView* _Nullable)excluded;
- (void)persistDesktopSession;
@end

static BOOL MOSAICIsDestroyableSystemWindow(MosaicDesktopWindowView* window) {
    return [window.windowIdentifier hasPrefix:@"mosaic.system."];
}

static NSString* MOSAICSystemWindowDiagnosticName(MosaicDesktopWindowView* window) {
    NSString* title = window.titleLabel.text.length > 0 ? window.titleLabel.text : @"System window";
    return window.windowIdentifier.length > 0
        ? [NSString stringWithFormat:@"%@ [%@]", title, window.windowIdentifier]
        : title;
}

static UIViewController* _Nullable MOSAICChildControllerOwnedByWindow(
    MosaicDesktopController* owner, MosaicDesktopWindowView* window) {
    for (UIViewController* child in owner.childViewControllers.copy) {
        if (child.viewIfLoaded != nil && [child.view isDescendantOfView:window.contentView]) {
            return child;
        }
    }
    return nil;
}

@interface MosaicDesktopController (MosaicSystemWindowLifecycle)
- (void)mosaic_systemLifecycleDesktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)mosaic_systemLifecycleDesktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
@end

@implementation MosaicDesktopController (MosaicSystemWindowLifecycle)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSArray<NSArray<NSString*>*>* pairs = @[
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestFocus:)),
               NSStringFromSelector(@selector(mosaic_systemLifecycleDesktopWindowDidRequestFocus:)) ],
            @[ NSStringFromSelector(@selector(desktopWindowDidRequestClose:)),
               NSStringFromSelector(@selector(mosaic_systemLifecycleDesktopWindowDidRequestClose:)) ],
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

- (void)mosaic_systemLifecycleDesktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window {
    [self mosaic_systemLifecycleDesktopWindowDidRequestFocus:window];
    if (window != nil && MOSAICIsDestroyableSystemWindow(window) &&
        !window.mosaic_lifecycleIsClosing) {
        self.activeContextLabel.text = window.titleLabel.text.length > 0
            ? window.titleLabel.text : @"Mosaic";
    }
}

- (void)mosaic_systemLifecycleDesktopWindowDidRequestClose:(MosaicDesktopWindowView*)window {
    if (window == nil || !MOSAICIsDestroyableSystemWindow(window)) {
        [self mosaic_systemLifecycleDesktopWindowDidRequestClose:window];
        return;
    }
    if (window.mosaic_lifecycleIsClosing) return;

    BOOL wasFocused = [self mosaic_lifecycleFocusedWindow] == window;
    NSString* diagnosticName = MOSAICSystemWindowDiagnosticName(window);
    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Closing system window: %@", diagnosticName]];

    [window mosaic_lifecyclePrepareForRemoval];
    UIViewController* child = MOSAICChildControllerOwnedByWindow(self, window);
    if (child != nil) {
        [child willMoveToParentViewController:nil];
        [child.view.layer removeAllAnimations];
        [child.view removeFromSuperview];
        [child removeFromParentViewController];
    }

    if (window.windowIdentifier.length > 0) {
        [self.restoreFrames removeObjectForKey:window.windowIdentifier];
    }
    [window removeFromSuperview];

    if (wasFocused) {
        [self mosaic_lifecycleFocusFrontmostWindowExcluding:window];
    } else if ([self mosaic_lifecycleFocusedWindow] == nil) {
        self.activeContextLabel.text = MOSAICL(@"appearance.section.desktop");
    }

    if ([self respondsToSelector:@selector(persistDesktopSession)]) {
        [self persistDesktopSession];
    }

    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"System window destroyed: %@", diagnosticName]];
}

@end

NS_ASSUME_NONNULL_END
