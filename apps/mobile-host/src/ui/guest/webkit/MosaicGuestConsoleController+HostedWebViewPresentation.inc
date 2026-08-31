/*
 * Mosaic — hosted native WebKit presentation integration
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: places hosted WKWebView instances in the same guestCanvasView used by
 *         WindowServer-backed surfaces and derives UIKit geometry through the
 *         authoritative guest-logical -> host mapping already owned there.
 *
 * Changelog:
 * - 2026-08-31: keep hosted WebKit at the conservative back of guestCanvasView
 *               until Mosaic has explicit cross-family guest ordering semantics.
 * - 2026-08-31: reject the controller's historical logical-size fallback; only
 *               AppKit state, active surfaces or the first root WebView may own it.
 * - 2026-08-31: preserve WebKit across AppKit guest-state rebuilds and track the
 *               authoritative guest logical size instead of the 1400x900 default.
 * - 2026-08-31: share guestCanvasView geometry/layout with WindowServer surfaces.
 */

#include <math.h>

@interface MOSAICHostedWebViewPresentationMetadata : NSObject
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) BOOL hasLogicalFrame;
@end

@implementation MOSAICHostedWebViewPresentationMetadata
@end

@interface MOSAICHostedWebViewPresentationContext : NSObject
@property(nonatomic, assign) CGSize logicalScreenSize;
@end

@implementation MOSAICHostedWebViewPresentationContext
@end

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

static MOSAICHostedWebViewPresentationMetadata*
MosaicHostedPresentationMetadata(MOSAICHostedWebViewState* state) {
    if (state == nil) return nil;
    MOSAICHostedWebViewPresentationMetadata* metadata =
        objc_getAssociatedObject(state, MosaicHostedWebViewPresentationMetadataKey);
    if (metadata == nil) {
        metadata = [[MOSAICHostedWebViewPresentationMetadata alloc] init];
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
        context = [[MOSAICHostedWebViewPresentationContext alloc] init];
        objc_setAssociatedObject(manager, MosaicHostedWebViewPresentationContextKey,
                                 context, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return context;
}

static BOOL MosaicHostedValidLogicalSize(CGSize size) {
    return isfinite(size.width) && isfinite(size.height) &&
           size.width > 1.0 && size.height > 1.0;
}

static void MosaicHostedRememberLogicalSize(MOSAICHostedWebViewManager* manager,
                                            CGSize size) {
    if (!MosaicHostedValidLogicalSize(size)) return;
    MosaicHostedPresentationContext(manager).logicalScreenSize = size;
}

static void MosaicHostedActivateGuestCanvas(MOSAICHostedWebViewManager* manager) {
    MosaicGuestConsoleController* owner = manager.owner;
    if (owner == nil || manager.states.count == 0) return;

    // Hosted WebKit is a graphical guest surface. Reuse the exact presentation
    // container/chrome policy used by WindowServer-backed guests instead of
    // layering a second fullscreen view directly onto the controller root.
    owner.consoleView.hidden = YES;
    owner.guestSurfaceView.hidden = NO;
    [owner.navigationController setNavigationBarHidden:YES animated:NO];
    owner.guestCloseButton.hidden = NO;
    [owner.activityView stopAnimating];
}

static CGSize MosaicHostedLogicalScreenSize(MOSAICHostedWebViewManager* manager) {
    MOSAICHostedWebViewPresentationContext* context =
        MosaicHostedPresentationContext(manager);
    if (MosaicHostedValidLogicalSize(context.logicalScreenSize))
        return context.logicalScreenSize;

    // MosaicGuestConsoleController starts with a historical 1400x900 fallback.
    // That value is not guest state and must never become WebKit geometry merely
    // because no real surface has arrived yet. An active surface path promotes
    // guestLogicalSize into the context from mosaic_webkitLayoutFromWindowServer.
    return CGSizeZero;
}

static CGRect MosaicHostedPresentationFrame(MOSAICHostedWebViewManager* manager,
                                            MOSAICHostedWebViewState* state,
                                            MOSAICHostedWebViewPresentationMetadata* metadata) {
    MosaicGuestConsoleController* owner = manager.owner;
    UIView* canvas = owner.guestCanvasView;
    if (canvas == nil || state == nil) return CGRectZero;
    if (state.fillsHostView) return canvas.bounds;
    if (metadata == nil || !metadata.hasLogicalFrame) return state.webView.frame;

    const CGSize screenSize = MosaicHostedLogicalScreenSize(manager);
    SEL mappingSelector = @selector(mosaic_qtHostFrameForLogicalFrame:screenSize:);
    if (!MosaicHostedValidLogicalSize(screenSize) ||
        ![owner respondsToSelector:mappingSelector]) {
        // The WindowServer mapping is the single source of truth. Do not add a
        // second scaling formula here; leaving the last valid frame is safer
        // than silently diverging from the surface presenter.
        return state.webView.frame;
    }
    return [owner mosaic_qtHostFrameForLogicalFrame:metadata.logicalFrame
                                         screenSize:screenSize];
}

static void MosaicHostedLayoutState(MOSAICHostedWebViewManager* manager,
                                    MOSAICHostedWebViewState* state) {
    MosaicGuestConsoleController* owner = manager.owner;
    UIView* canvas = owner.guestCanvasView;
    if (owner == nil || canvas == nil || state.webView == nil) return;

    MOSAICHostedWebViewPresentationMetadata* metadata =
        MosaicHostedPresentationMetadata(state);
    if (!metadata.hasLogicalFrame) {
        // Before first reparenting the native WKWebView still carries the guest
        // frame supplied to its materializer. Preserve that logical rectangle;
        // all later UIKit frames are derived values only.
        metadata.logicalFrame = state.webView.frame;
        metadata.hasLogicalFrame = YES;
    }

    if (!MosaicHostedValidLogicalSize(MosaicHostedLogicalScreenSize(manager)) &&
        !state.fillsHostView && CGRectGetWidth(metadata.logicalFrame) > 1.0 &&
        CGRectGetHeight(metadata.logicalFrame) > 1.0) {
        MosaicHostedRememberLogicalSize(manager, CGSizeMake(
            MAX(1.0, CGRectGetMaxX(metadata.logicalFrame)),
            MAX(1.0, CGRectGetMaxY(metadata.logicalFrame))));
    }

    if (state.webView.superview != canvas) {
        [state.webView removeFromSuperview];
        // Cross-family ordering is not part of the current protocol. Insert at
        // the back so reattaching WebKit after an AppKit-state rebuild cannot
        // silently cover native AppKit controls or WindowServer/input surfaces.
        [canvas insertSubview:state.webView atIndex:0];
    }

    state.webView.frame = MosaicHostedPresentationFrame(manager, state, metadata);
    state.webView.userInteractionEnabled = YES;

    // Do not manufacture a parallel z-order. WindowServer surface layers keep
    // their server-owned zPosition and its input overlay remains authoritative
    // when present. WebKit-only guests therefore receive UIKit input natively,
    // while mixed surface families never double-dispatch the same touch stream.
}

static void MosaicHostedLayoutAllStates(MOSAICHostedWebViewManager* manager) {
    if (manager == nil) return;
    MosaicHostedActivateGuestCanvas(manager);
    for (MOSAICHostedWebViewState* state in manager.states.allValues) {
        MosaicHostedLayoutState(manager, state);
    }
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
        MOSAICHostedWebViewPresentationMetadata* metadata =
            MosaicHostedPresentationMetadata(state);
        metadata.logicalFrame = CGRectMake([record[@"x"] doubleValue],
                                            [record[@"y"] doubleValue],
                                            [record[@"width"] doubleValue],
                                            [record[@"height"] doubleValue]);
        metadata.hasLogicalFrame = YES;

        // A single origin-aligned WebView is the usual system-WebKit window
        // content view (including Wry). Until another graphical path supplies a
        // more authoritative screen size, let that root view define the logical
        // canvas instead of inheriting MosaicGuestConsoleController's fallback.
        if (self.states.count == 1 &&
            fabs(CGRectGetMinX(metadata.logicalFrame)) <= 1.0 &&
            fabs(CGRectGetMinY(metadata.logicalFrame)) <= 1.0 &&
            CGRectGetWidth(metadata.logicalFrame) > 1.0 &&
            CGRectGetHeight(metadata.logicalFrame) > 1.0) {
            MosaicHostedRememberLogicalSize(self, metadata.logicalFrame.size);
        }
    }

    // This also catches transactional materialization where the state appears
    // only on webViewConstructionComplete, plus synchronous child WebViews.
    MosaicHostedLayoutAllStates(self);
}
@end

@interface MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer;
- (void)mosaic_webkitPresentGuestState:(NSDictionary*)state;
@end

@implementation MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer {
    // After method exchange this invokes the authoritative WindowServer layout.
    [self mosaic_webkitLayoutFromWindowServer];
    MOSAICHostedWebViewManager* manager =
        objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager == nil) return;

    // WindowServer/Metal paths set guestLogicalSize and expose their input view.
    // When either is active, that screen size supersedes an earlier WebKit-only
    // root estimate and all hosted WebViews are remapped in the same pass.
    if ((!self.guestImageView.hidden || !self.guestMetalView.hidden) &&
        MosaicHostedValidLogicalSize(self.guestLogicalSize)) {
        MosaicHostedRememberLogicalSize(manager, self.guestLogicalSize);
    }
    MosaicHostedLayoutAllStates(manager);
}

- (void)mosaic_webkitPresentGuestState:(NSDictionary*)state {
    // The generic AppKit state presenter rebuilds guestCanvasView children. Let
    // it remain authoritative, then restore hosted WebViews in the same canvas
    // before returning so a Cocoa state update cannot detach native WebKit.
    [self mosaic_webkitPresentGuestState:state];

    MOSAICHostedWebViewManager* manager =
        objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager == nil || ![state[@"visible"] boolValue]) return;
    const CGSize logicalSize = CGSizeMake([state[@"width"] doubleValue],
                                          [state[@"height"] doubleValue]);
    MosaicHostedRememberLogicalSize(manager, logicalSize);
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
