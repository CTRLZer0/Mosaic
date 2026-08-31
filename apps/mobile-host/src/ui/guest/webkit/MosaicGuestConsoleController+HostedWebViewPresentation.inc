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
 * - 2026-08-31: share guestCanvasView geometry/layout with WindowServer surfaces.
 */

@interface MOSAICHostedWebViewPresentationMetadata : NSObject
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) BOOL hasLogicalFrame;
@end

@implementation MOSAICHostedWebViewPresentationMetadata
@end

static const void* MosaicHostedWebViewPresentationMetadataKey =
    &MosaicHostedWebViewPresentationMetadataKey;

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

static CGRect MosaicHostedPresentationFrame(MosaicGuestConsoleController* owner,
                                            MOSAICHostedWebViewState* state,
                                            MOSAICHostedWebViewPresentationMetadata* metadata) {
    UIView* canvas = owner.guestCanvasView;
    if (canvas == nil || state == nil) return CGRectZero;
    if (state.fillsHostView) return canvas.bounds;
    if (metadata == nil || !metadata.hasLogicalFrame) return state.webView.frame;

    const CGSize screenSize = owner.guestLogicalSize;
    SEL mappingSelector = @selector(mosaic_qtHostFrameForLogicalFrame:screenSize:);
    if (screenSize.width <= 0.0 || screenSize.height <= 0.0 ||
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

    if (state.webView.superview != canvas) {
        [state.webView removeFromSuperview];
        [canvas addSubview:state.webView];
    }

    state.webView.frame = MosaicHostedPresentationFrame(owner, state, metadata);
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
    }

    // This also catches transactional materialization where the state appears
    // only on webViewConstructionComplete, plus synchronous child WebViews.
    MosaicHostedLayoutAllStates(self);
}
@end

@interface MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer;
@end

@implementation MosaicGuestConsoleController (MosaicHostedWebViewPresentationLayout)
- (void)mosaic_webkitLayoutFromWindowServer {
    // After method exchange this invokes the authoritative WindowServer layout.
    [self mosaic_webkitLayoutFromWindowServer];
    MOSAICHostedWebViewManager* manager =
        objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager != nil) MosaicHostedLayoutAllStates(manager);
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
    }
}
