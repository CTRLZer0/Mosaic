/*
 * Mosaic — hosted native WebKit presentation integration
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: attaches native WKWebView instances to the guestCanvasView owned by
 *         the current mobile-host presenter. Geometry is derived through the
 *         existing guest-logical -> host mapper used by the hardware-tested
 *         QPA/WindowServer path; this module does not create or mutate
 *         WindowServer windows and does not implement a second scaling model.
 *
 * Changelog:
 * - 2026-09-01: align strictly with current main: accept logical desktop size
 *               only from real AppKit state or active QPA/Metal presentation.
 * - 2026-08-31: keep hosted WebKit at the conservative back of guestCanvasView.
 * - 2026-08-31: share guestCanvasView geometry/layout with current presenters.
 */

#include <math.h>

@interface MOSAICHostedWebViewPresentationMetadata : NSObject
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) BOOL hasLogicalFrame;
@end
@implementation MOSAICHostedWebViewPresentationMetadata @end

@interface MOSAICHostedWebViewPresentationContext : NSObject
@property(nonatomic, assign) CGSize logicalScreenSize;
@property(nonatomic, assign) BOOL hasLogicalScreenSize;
@end
@implementation MOSAICHostedWebViewPresentationContext @end

static const void* MosaicHostedWebViewPresentationMetadataKey =
    &MosaicHostedWebViewPresentationMetadataKey;
static const void* MosaicHostedWebViewPresentationContextKey =
    &MosaicHostedWebViewPresentationContextKey;

@interface MosaicGuestConsoleController (MosaicHostedWebViewPresentationPrivate)
@property(nonatomic, strong) UITextView* consoleView;
@property(nonatomic, strong) UIActivityIndicatorView* activityView;
@property(nonatomic, strong) UIView* guestSurfaceView;
@property(nonatomic, strong) UIView* guestCanvasView;
@property(nonatomic, strong) UIView* guestMetalView;
@property(nonatomic, strong) UIView* guestImageView;
@property(nonatomic, strong) UIButton* guestCloseButton;
@property(nonatomic, assign) CGSize guestLogicalSize;
- (CGRect)mosaic_qtHostFrameForLogicalFrame:(CGRect)frame screenSize:(CGSize)screenSize;
- (void)mosaic_layoutFromWindowServer;
- (void)presentGuestState:(NSDictionary*)state;
@end

static BOOL MosaicHostedValidLogicalSize(CGSize size) {
    return isfinite(size.width) && isfinite(size.height) &&
           size.width > 1.0 && size.height > 1.0;
}

static MOSAICHostedWebViewPresentationMetadata*
MosaicHostedPresentationMetadata(MOSAICHostedWebViewState* state) {
    if (state == nil) return nil;
    MOSAICHostedWebViewPresentationMetadata* metadata =
        objc_getAssociatedObject(state, MosaicHostedWebViewPresentationMetadataKey);
    if (metadata == nil) {
        metadata = [MOSAICHostedWebViewPresentationMetadata new];
        objc_setAssociatedObject(state, MosaicHostedWebViewPresentationMetadataKey,
                                 metadata, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return metadata;
}

static MOSAICHostedWebViewPresentationContext*
MosaicHostedPresentationContext(MOSAICHostedWebViewManager* manager) {
    if (manager == nil) return nil;
    MOSAICHostedWebViewPresentationContext* context =
        objc_getAssociatedObject(manager, MosaicHostedWebViewPresentationContextKey);
    if (context == nil) {
        context = [MOSAICHostedWebViewPresentationContext new];
        objc_setAssociatedObject(manager, MosaicHostedWebViewPresentationContextKey,
                                 context, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return context;
}

static void MosaicHostedObserveLogicalScreenSize(MOSAICHostedWebViewManager* manager,
                                                 CGSize size) {
    if (manager == nil || !MosaicHostedValidLogicalSize(size)) return;
    MOSAICHostedWebViewPresentationContext* context = MosaicHostedPresentationContext(manager);
    context.logicalScreenSize = size;
    context.hasLogicalScreenSize = YES;
}

static CGSize MosaicHostedLogicalScreenSize(MOSAICHostedWebViewManager* manager) {
    MOSAICHostedWebViewPresentationContext* context = MosaicHostedPresentationContext(manager);
    return context.hasLogicalScreenSize ? context.logicalScreenSize : CGSizeZero;
}

static void MosaicHostedActivateGuestCanvas(MOSAICHostedWebViewManager* manager) {
    MosaicGuestConsoleController* owner = manager.owner;
    if (owner == nil) return;
    owner.consoleView.hidden = YES;
    owner.guestSurfaceView.hidden = NO;
    [owner.navigationController setNavigationBarHidden:YES animated:NO];
    owner.guestCloseButton.hidden = NO;
    [owner.activityView stopAnimating];
}

static BOOL MosaicHostedLayoutState(MOSAICHostedWebViewManager* manager,
                                    MOSAICHostedWebViewState* state) {
    MosaicGuestConsoleController* owner = manager.owner;
    UIView* canvas = owner.guestCanvasView;
    if (owner == nil || canvas == nil || state == nil || state.webView == nil) return NO;

    MOSAICHostedWebViewPresentationMetadata* metadata = MosaicHostedPresentationMetadata(state);
    if (!metadata.hasLogicalFrame) {
        metadata.logicalFrame = state.webView.frame;
        metadata.hasLogicalFrame = YES;
    }

    CGRect hostFrame = CGRectZero;
    if (state.fillsHostView) {
        hostFrame = canvas.bounds;
    } else {
        const CGSize logicalScreenSize = MosaicHostedLogicalScreenSize(manager);
        if (!metadata.hasLogicalFrame || !MosaicHostedValidLogicalSize(logicalScreenSize) ||
            ![owner respondsToSelector:@selector(mosaic_qtHostFrameForLogicalFrame:screenSize:)]) {
            // Current main has no generic native-child WindowServer contract.
            // Do not infer the desktop size from the WKWebView itself or leave
            // a transient root-controller attachment visible in host coordinates.
            [state.webView removeFromSuperview];
            return NO;
        }
        hostFrame = [owner mosaic_qtHostFrameForLogicalFrame:metadata.logicalFrame
                                                  screenSize:logicalScreenSize];
        if (CGRectIsEmpty(hostFrame)) {
            [state.webView removeFromSuperview];
            return NO;
        }
    }

    if (state.webView.superview != canvas) {
        [state.webView removeFromSuperview];
        // Mixed surface ordering is not defined by current main. Keep WebKit at
        // the conservative back; QPA/Metal input overlays remain authoritative.
        [canvas insertSubview:state.webView atIndex:0];
    }
    state.webView.frame = hostFrame;
    state.webView.userInteractionEnabled = YES;
    return !state.webView.hidden;
}

static void MosaicHostedLayoutAllStates(MOSAICHostedWebViewManager* manager) {
    if (manager == nil) return;
    BOOL hasVisibleHostedView = NO;
    for (MOSAICHostedWebViewState* state in manager.states.allValues) {
        hasVisibleHostedView |= MosaicHostedLayoutState(manager, state);
    }
    if (hasVisibleHostedView) MosaicHostedActivateGuestCanvas(manager);
}

@interface MOSAICHostedWebViewManager (MosaicHostedPresentationProvider)
- (void)mosaic_presentationHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedPresentationProvider)
- (void)mosaic_presentationHandleRecord:(NSDictionary*)record {
    [self mosaic_presentationHandleRecord:record];

    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    if (state != nil && !state.fillsHostView &&
        ([op isEqualToString:@"create"] || [op isEqualToString:@"setFrame"])) {
        MOSAICHostedWebViewPresentationMetadata* metadata = MosaicHostedPresentationMetadata(state);
        metadata.logicalFrame = CGRectMake([record[@"x"] doubleValue],
                                            [record[@"y"] doubleValue],
                                            [record[@"width"] doubleValue],
                                            [record[@"height"] doubleValue]);
        metadata.hasLogicalFrame = YES;
    }

    // Transactional creation can materialize only on constructionComplete, so
    // every record is a valid opportunity to attach a newly-created native view.
    MosaicHostedLayoutAllStates(self);
}
@end

@interface MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer;
- (void)mosaic_webkitPresentGuestState:(NSDictionary*)state;
@end

@implementation MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer {
    // Preserve the exact current-main WindowServer/QPA layout first.
    [self mosaic_webkitLayoutFromWindowServer];

    MOSAICHostedWebViewManager* manager =
        objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager == nil) return;

    // QPA and Metal are the current tested producers that promote
    // guestLogicalSize from the historical controller fallback to real state.
    if ((!self.guestImageView.hidden || !self.guestMetalView.hidden) &&
        MosaicHostedValidLogicalSize(self.guestLogicalSize)) {
        MosaicHostedObserveLogicalScreenSize(manager, self.guestLogicalSize);
    }
    MosaicHostedLayoutAllStates(manager);
}

- (void)mosaic_webkitPresentGuestState:(NSDictionary*)state {
    // The current AppKit presenter owns reconstruction of simple native views.
    // Run it first, then reattach hosted WebKit because that presenter removes
    // unknown guestCanvasView children by design.
    [self mosaic_webkitPresentGuestState:state];

    MOSAICHostedWebViewManager* manager =
        objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager == nil || ![state[@"visible"] boolValue]) return;

    MosaicHostedObserveLogicalScreenSize(
        manager, CGSizeMake([state[@"width"] doubleValue], [state[@"height"] doubleValue]));
    MosaicHostedLayoutAllStates(manager);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallPresentationProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass != Nil) {
        Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
        Method replacement = class_getInstanceMethod(
            managerClass, @selector(mosaic_presentationHandleRecord:));
        if (current != NULL && replacement != NULL)
            method_exchangeImplementations(current, replacement);
    }

    Class ownerClass = NSClassFromString(@"MosaicGuestConsoleController");
    if (ownerClass != Nil) {
        Method currentLayout = class_getInstanceMethod(
            ownerClass, @selector(mosaic_layoutFromWindowServer));
        Method replacementLayout = class_getInstanceMethod(
            ownerClass, @selector(mosaic_webkitLayoutFromWindowServer));
        if (currentLayout != NULL && replacementLayout != NULL)
            method_exchangeImplementations(currentLayout, replacementLayout);

        Method currentState = class_getInstanceMethod(ownerClass, @selector(presentGuestState:));
        Method replacementState = class_getInstanceMethod(
            ownerClass, @selector(mosaic_webkitPresentGuestState:));
        if (currentState != NULL && replacementState != NULL)
            method_exchangeImplementations(currentState, replacementState);
    }
}
