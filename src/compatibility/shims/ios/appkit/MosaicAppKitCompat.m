/*
 * Mosaic — AppKit compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: core AppKit lifecycle, responder, view, and window bridge.
 * Changelog:
 * - 2026-08-27 — move the facade into the shared compatibility layer.
 * - 2026-08-28 — implement the guest lifecycle and streamed OpenGL surface.
 * - 2026-08-28 — leave optional classes, data exports, and generated symbols to
 *                dedicated AppKit surfaces.
 * - 2026-08-28 — split input and OpenGL implementations into dedicated surfaces.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"

#include <stdio.h>
#include <objc/runtime.h>

@protocol NSApplicationDelegate <NSObject>
@optional
- (void)applicationDidFinishLaunching:(NSNotification*)notification;
@end
@class NSCoder;
@class NSEvent;
@class NSMenu;
@class NSTrackingArea;
@class NSUndoManager;
@class NSWindow;
@interface NSAppearance : MOSAICAppKitStub
+ (instancetype)currentAppearance;
@end

typedef NSUInteger NSWindowStyleMask;
typedef NSUInteger NSBackingStoreType;

@class NSApplication;
NSApplication* NSApp = nil;
const CGPoint NSZeroPoint = {0.0, 0.0};

static NSMutableDictionary* MosaicWindowState;
static NSMutableArray<NSDictionary*>* MosaicViews;
static volatile BOOL MosaicApplicationRunning = NO;
NSView* MosaicEventView = nil;
NSWindow* MosaicEventWindow = nil;
static char MosaicApplicationMenuKey;
static char MosaicApplicationServicesMenuKey;
static char MosaicApplicationWindowsMenuKey;
static char MosaicViewFocusRingTypeKey;
static char MosaicViewTrackingAreasKey;
static char MosaicViewDraggedTypesKey;
static char MosaicViewPostsFrameChangedNotificationsKey;
static char MosaicWindowDelegateKey;
static char MosaicWindowRestorableKey;
static char MosaicWindowLevelKey;
static char MosaicWindowTabbingModeKey;
static char MosaicWindowHidesOnDeactivateKey;
static char MosaicWindowCollectionBehaviorKey;
static char MosaicWindowTitlebarTransparentKey;
static char MosaicWindowAlphaValueKey;
static char MosaicWindowDocumentEditedKey;
static char MosaicWindowExcludedFromWindowsMenuKey;
static char MosaicWindowHasShadowKey;
static char MosaicWindowIgnoresMouseEventsKey;
static char MosaicWindowAcceptsMouseMovedEventsKey;

static void MosaicPostWindowNotification(NSString* name, NSWindow* window) {
    if (name == nil || window == nil) {
        return;
    }
    [[NSNotificationCenter defaultCenter] postNotificationName:name object:window];
}


// AppKit's responder root keeps the responder chain functional and forwards
// unhandled input to the next responder instead of exposing an inert class.
@interface NSResponder : MOSAICAppKitStub <NSCoding>
@property(nonatomic, weak) NSResponder* nextResponder;
- (instancetype)initWithCoder:(NSCoder*)coder;
- (void)encodeWithCoder:(NSCoder*)coder;
- (BOOL)tryToPerform:(SEL)action with:(id)object;
- (BOOL)performKeyEquivalent:(NSEvent*)event;
- (id)validRequestorForSendType:(NSPasteboardType)sendType
                     returnType:(NSPasteboardType)returnType;
- (void)mouseDown:(NSEvent*)event;
- (void)rightMouseDown:(NSEvent*)event;
- (void)otherMouseDown:(NSEvent*)event;
- (void)mouseUp:(NSEvent*)event;
- (void)rightMouseUp:(NSEvent*)event;
- (void)otherMouseUp:(NSEvent*)event;
- (void)mouseMoved:(NSEvent*)event;
- (void)mouseDragged:(NSEvent*)event;
- (void)mouseCancelled:(NSEvent*)event;
- (void)scrollWheel:(NSEvent*)event;
- (void)rightMouseDragged:(NSEvent*)event;
- (void)otherMouseDragged:(NSEvent*)event;
- (void)mouseEntered:(NSEvent*)event;
- (void)mouseExited:(NSEvent*)event;
- (void)keyDown:(NSEvent*)event;
- (void)keyUp:(NSEvent*)event;
- (void)flagsChanged:(NSEvent*)event;
- (void)tabletPoint:(NSEvent*)event;
- (void)tabletProximity:(NSEvent*)event;
- (void)cursorUpdate:(NSEvent*)event;
- (void)magnifyWithEvent:(NSEvent*)event;
- (void)rotateWithEvent:(NSEvent*)event;
- (void)swipeWithEvent:(NSEvent*)event;
- (void)beginGestureWithEvent:(NSEvent*)event;
- (void)endGestureWithEvent:(NSEvent*)event;
- (void)smartMagnifyWithEvent:(NSEvent*)event;
- (void)changeModeWithEvent:(NSEvent*)event;
- (void)touchesBeganWithEvent:(NSEvent*)event;
- (void)touchesMovedWithEvent:(NSEvent*)event;
- (void)touchesEndedWithEvent:(NSEvent*)event;
- (void)touchesCancelledWithEvent:(NSEvent*)event;
- (void)quickLookWithEvent:(NSEvent*)event;
- (void)pressureChangeWithEvent:(NSEvent*)event;
- (void)contextMenuKeyDown:(NSEvent*)event;
- (void)noResponderFor:(SEL)eventSelector;
@property(nonatomic, readonly) BOOL acceptsFirstResponder;
- (BOOL)becomeFirstResponder;
- (BOOL)resignFirstResponder;
- (void)interpretKeyEvents:(NSArray<NSEvent*>*)eventArray;
- (void)flushBufferedKeyEvents;
@property(nonatomic, strong) NSMenu* menu;
- (void)showContextHelp:(id)sender;
- (void)helpRequested:(NSEvent*)eventPtr;
- (BOOL)shouldBeTreatedAsInkEvent:(NSEvent*)event;
- (BOOL)wantsScrollEventsForSwipeTrackingOnAxis:(NSEventGestureAxis)axis;
- (BOOL)wantsForwardedScrollEventsForAxis:(NSEventGestureAxis)axis;
- (id)supplementalTargetForAction:(SEL)action sender:(id)sender;
- (void)doCommandBySelector:(SEL)selector;
- (BOOL)validateProposedFirstResponder:(NSResponder*)responder forEvent:(NSEvent*)event;
- (void)presentError:(NSError*)error
       modalForWindow:(NSWindow*)window
             delegate:(id)delegate
     didPresentSelector:(SEL)didPresentSelector
          contextInfo:(void*)contextInfo;
- (BOOL)presentError:(NSError*)error;
- (NSError*)willPresentError:(NSError*)error;
- (void)performTextFinderAction:(id)sender;
- (void)newWindowForTab:(id)sender;
- (void)showWritingTools:(id)sender;
- (BOOL)performMnemonic:(NSString*)string;
- (NSUndoManager*)undoManager;
@end

@implementation NSResponder
- (instancetype)initWithCoder:(NSCoder*)coder {
    (void)coder;
    return [super init];
}

- (void)encodeWithCoder:(NSCoder*)coder {
    (void)coder;
}

- (BOOL)tryToPerform:(SEL)action with:(id)object {
    if (action != NULL && [self respondsToSelector:action]) {
        typedef void (*MOSAICResponderAction)(id, SEL, id);
        ((MOSAICResponderAction)objc_msgSend)(self, action, object);
        return YES;
    }
    return self.nextResponder != nil
        ? [self.nextResponder tryToPerform:action with:object]
        : NO;
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
    return self.nextResponder != nil
        ? [self.nextResponder performKeyEquivalent:event]
        : NO;
}

- (id)validRequestorForSendType:(NSPasteboardType)sendType
                      returnType:(NSPasteboardType)returnType {
    return self.nextResponder != nil
        ? [self.nextResponder validRequestorForSendType:sendType returnType:returnType]
        : nil;
}

#define MOSAIC_RESPONDER_FORWARD_EVENT(name) \
- (void)name:(NSEvent*)event { \
    if (self.nextResponder != nil) [self.nextResponder name:event]; \
}

MOSAIC_RESPONDER_FORWARD_EVENT(mouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseMoved)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseCancelled)
MOSAIC_RESPONDER_FORWARD_EVENT(scrollWheel)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseEntered)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseExited)
MOSAIC_RESPONDER_FORWARD_EVENT(keyDown)
MOSAIC_RESPONDER_FORWARD_EVENT(keyUp)
MOSAIC_RESPONDER_FORWARD_EVENT(flagsChanged)
MOSAIC_RESPONDER_FORWARD_EVENT(tabletPoint)
MOSAIC_RESPONDER_FORWARD_EVENT(tabletProximity)
MOSAIC_RESPONDER_FORWARD_EVENT(cursorUpdate)
MOSAIC_RESPONDER_FORWARD_EVENT(magnifyWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(rotateWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(swipeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(beginGestureWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(endGestureWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(smartMagnifyWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(changeModeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesBeganWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesMovedWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesEndedWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesCancelledWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(quickLookWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(pressureChangeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(contextMenuKeyDown)
MOSAIC_RESPONDER_FORWARD_EVENT(helpRequested)
#undef MOSAIC_RESPONDER_FORWARD_EVENT

- (void)noResponderFor:(SEL)eventSelector {
    (void)eventSelector;
}

- (BOOL)acceptsFirstResponder { return NO; }
- (BOOL)becomeFirstResponder { return YES; }
- (BOOL)resignFirstResponder { return YES; }
- (void)interpretKeyEvents:(NSArray<NSEvent*>*)eventArray {
    (void)eventArray;
}
- (void)flushBufferedKeyEvents {}
- (void)showContextHelp:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder showContextHelp:sender];
}
- (BOOL)shouldBeTreatedAsInkEvent:(NSEvent*)event {
    (void)event;
    return NO;
}
- (BOOL)wantsScrollEventsForSwipeTrackingOnAxis:(NSEventGestureAxis)axis {
    (void)axis;
    return NO;
}
- (BOOL)wantsForwardedScrollEventsForAxis:(NSEventGestureAxis)axis {
    (void)axis;
    return NO;
}
- (id)supplementalTargetForAction:(SEL)action sender:(id)sender {
    (void)action;
    (void)sender;
    return nil;
}
- (void)doCommandBySelector:(SEL)selector {
    if (selector != NULL && [self respondsToSelector:selector]) {
        typedef void (*MOSAICResponderCommand)(id, SEL, id);
        ((MOSAICResponderCommand)objc_msgSend)(self, selector, nil);
    } else if (self.nextResponder != nil) {
        [self.nextResponder doCommandBySelector:selector];
    }
}
- (BOOL)validateProposedFirstResponder:(NSResponder*)responder forEvent:(NSEvent*)event {
    return self.nextResponder != nil
        ? [self.nextResponder validateProposedFirstResponder:responder forEvent:event]
        : YES;
}
- (void)presentError:(NSError*)error
       modalForWindow:(NSWindow*)window
             delegate:(id)delegate
     didPresentSelector:(SEL)didPresentSelector
          contextInfo:(void*)contextInfo {
    if (self.nextResponder != nil) {
        [self.nextResponder presentError:error
                           modalForWindow:window
                                 delegate:delegate
                         didPresentSelector:didPresentSelector
                              contextInfo:contextInfo];
    }
}
- (BOOL)presentError:(NSError*)error {
    return self.nextResponder != nil ? [self.nextResponder presentError:error] : NO;
}
- (NSError*)willPresentError:(NSError*)error { return error; }
- (void)performTextFinderAction:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder performTextFinderAction:sender];
}
- (void)newWindowForTab:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder newWindowForTab:sender];
}
- (void)showWritingTools:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder showWritingTools:sender];
}
- (BOOL)performMnemonic:(NSString*)string {
    (void)string;
    return NO;
}
- (NSUndoManager*)undoManager {
    return self.nextResponder != nil ? [self.nextResponder undoManager] : nil;
}
@end

static void MosaicPublishUI(void) {
    if (MosaicWindowState == nil) {
        return;
    }
    NSMutableDictionary* state = [MosaicWindowState mutableCopy];
    state[@"views"] = MosaicViews ?: @[];
    NSError* error = nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:state options:0 error:&error];
    if (data == nil || error != nil) {
        return;
    }
    NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    fprintf(stdout, "__MOSAIC_UI__%s\n", json.UTF8String);
    fflush(stdout);
}

@interface NSView : NSResponder
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isHidden) BOOL hidden;
@property(nonatomic, assign) BOOL wantsLayer;
@property(nonatomic, strong) id layer;
@property(nonatomic, weak) NSView* superview;
@property(nonatomic, copy) NSArray<NSView*>* subviews;
- (instancetype)initWithFrame:(CGRect)frame;
- (void)addSubview:(NSView*)view;
- (void)setFrameOrigin:(CGPoint)origin;
- (void)setFrameSize:(CGSize)size;
- (void)setNeedsDisplay:(BOOL)needsDisplay;
- (void)setViewsNeedDisplay:(BOOL)needsDisplay;
- (void)setFocusRingType:(NSInteger)focusRingType;
- (NSInteger)focusRingType;
- (void)addTrackingArea:(NSTrackingArea*)trackingArea;
- (void)removeTrackingArea:(NSTrackingArea*)trackingArea;
- (NSArray<NSTrackingArea*>*)trackingAreas;
- (void)registerForDraggedTypes:(NSArray*)types;
- (NSArray*)registeredDraggedTypes;
- (void)setPostsFrameChangedNotifications:(BOOL)postsFrameChangedNotifications;
- (BOOL)postsFrameChangedNotifications;
- (void)displayIfNeeded;
- (void)interpretKeyEvents:(NSArray*)events;
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange;
- (CGRect)bounds;
- (NSView*)hitTest:(CGPoint)point;
- (void)setBounds:(CGRect)bounds;
- (CGPoint)convertPoint:(CGPoint)point fromView:(NSView*)view;
- (CGPoint)convertPoint:(CGPoint)point toView:(NSView*)view;
- (CGRect)convertRectToBacking:(CGRect)rect;
- (CGRect)convertRect:(CGRect)rect toView:(NSView*)view;
- (CGSize)convertSizeToBacking:(CGSize)size;
- (UIEdgeInsets)safeAreaInsets;
- (NSWindow*)window;
- (NSDictionary*)mosaicDescription;
@end

@implementation NSView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super init];
    if (self) {
        _frame = frame;
        _subviews = @[];
    }
    return self;
}

- (void)setWantsLayer:(BOOL)wantsLayer {
    _wantsLayer = wantsLayer;
    if (!wantsLayer || self.layer != nil) {
        return;
    }
    // Qt creates Cocoa views before it knows which renderer will be selected.
    // Give layer-backed views a real Metal layer so both Qt Quick/RHI and
    // Cocoa OpenGL paths have a native drawable contract to query.
    CAMetalLayer* metalLayer = [CAMetalLayer layer];
    metalLayer.device = MTLCreateSystemDefaultDevice();
    metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    metalLayer.framebufferOnly = NO;
    metalLayer.frame = self.bounds;
    metalLayer.drawableSize = CGSizeMake(self.bounds.size.width,
                                         self.bounds.size.height);
    self.layer = metalLayer;
}

- (void)setLayer:(id)layer {
    _layer = layer;
    if ([layer isKindOfClass:[CALayer class]]) {
        MosaicTrackGuestLayer((CALayer*)layer);
    }
}

- (void)setFrame:(CGRect)frame {
    _frame = frame;
    if ([self.layer isKindOfClass:[CAMetalLayer class]]) {
        CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
        metalLayer.frame = self.bounds;
        metalLayer.drawableSize = CGSizeMake(frame.size.width, frame.size.height);
    }
    MosaicPublishUI();
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"view",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)addSubview:(NSView*)view {
    if (view == nil) {
        return;
    }
    if (MosaicViews == nil) {
        MosaicViews = [NSMutableArray array];
    }
    view.superview = self;
    view.nextResponder = self;
    self.subviews = [self.subviews arrayByAddingObject:view];
    [MosaicViews addObject:[view mosaicDescription]];
    MosaicPublishUI();
}

- (void)setFrameOrigin:(CGPoint)origin {
    self.frame = CGRectMake(origin.x, origin.y, self.frame.size.width, self.frame.size.height);
    MosaicPublishUI();
}

- (void)setFrameSize:(CGSize)size {
    self.frame = CGRectMake(self.frame.origin.x, self.frame.origin.y, size.width, size.height);
    MosaicPublishUI();
}

- (CGRect)bounds {
    return CGRectMake(0, 0, self.frame.size.width, self.frame.size.height);
}

- (NSView*)hitTest:(CGPoint)point {
    if (self.hidden || !CGRectContainsPoint(self.bounds, point)) {
        return nil;
    }
    for (NSView* subview in [self.subviews reverseObjectEnumerator]) {
        CGPoint subviewPoint = [self convertPoint:point toView:subview];
        NSView* hit = [subview hitTest:subviewPoint];
        if (hit != nil) {
            return hit;
        }
    }
    return self;
}

- (void)setBounds:(CGRect)bounds {
    self.frame = CGRectMake(self.frame.origin.x, self.frame.origin.y,
                            bounds.size.width, bounds.size.height);
    MosaicPublishUI();
}

- (CGRect)convertRectToBacking:(CGRect)rect {
    // The guest drawable is rendered at one point per pixel.  Returning an
    // identity conversion keeps GLFW's framebuffer query non-zero without
    // inventing a scale that would make the off-screen target inconsistent.
    return rect;
}

- (CGRect)convertRect:(CGRect)rect toView:(NSView*)view {
    if (view == nil || view == self) {
        return rect;
    }
    CGPoint origin = [self convertPoint:rect.origin toView:view];
    return CGRectMake(origin.x, origin.y, rect.size.width, rect.size.height);
}

- (CGSize)convertSizeToBacking:(CGSize)size { return size; }

- (UIEdgeInsets)safeAreaInsets { return UIEdgeInsetsZero; }

- (NSWindow*)window {
    NSView* ancestor = self;
    while (ancestor.superview != nil) {
        ancestor = ancestor.superview;
    }
    // Qt's QNSView instances are often installed directly as a window's
    // content view.  The bridge has no native AppKit window tree, so the
    // tracked Mosaic window is the correct owner for that root view too.
    return MosaicEventWindow;
}

- (CGPoint)convertPoint:(CGPoint)point fromView:(NSView*)view {
    // GLFW sends window coordinates (fromView:nil) to its content view. The
    // compatibility window has no title-bar offset, so that conversion is an
    // identity. For a non-nil sibling, account for the two simple frame
    // origins used by the bridge rather than returning the generic zero value.
    if (view == nil || view == self) {
        return point;
    }
    CGPoint fromOrigin = view.frame.origin;
    CGPoint toOrigin = self.frame.origin;
    return CGPointMake(point.x + fromOrigin.x - toOrigin.x,
                       point.y + fromOrigin.y - toOrigin.y);
}

- (CGPoint)convertPoint:(CGPoint)point toView:(NSView*)view {
    if (view == nil || view == self) {
        return point;
    }
    CGPoint fromOrigin = self.frame.origin;
    CGPoint toOrigin = view.frame.origin;
    return CGPointMake(point.x + fromOrigin.x - toOrigin.x,
                       point.y + fromOrigin.y - toOrigin.y);
}

- (void)setNeedsDisplay:(BOOL)needsDisplay {
    if (!needsDisplay || self.layer == nil ||
        ![self.layer respondsToSelector:@selector(setNeedsDisplay)]) {
        return;
    }
    ((void (*)(id, SEL))objc_msgSend)(self.layer, @selector(setNeedsDisplay));
}

- (void)setViewsNeedDisplay:(BOOL)needsDisplay {
    [self setNeedsDisplay:needsDisplay];
}
- (void)setFocusRingType:(NSInteger)focusRingType {
    // QNSView configures this AppKit-only enum while constructing a Cocoa
    // window. iOS has no focus-ring renderer, but the typed value must still
    // be accepted and observable without entering generic forwarding.
    objc_setAssociatedObject(self, &MosaicViewFocusRingTypeKey,
                             @(focusRingType), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSInteger)focusRingType {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicViewFocusRingTypeKey);
    return value != nil ? value.integerValue : 0;
}

- (void)addTrackingArea:(NSTrackingArea*)trackingArea {
    if (trackingArea == nil) return;
    NSMutableArray* areas = objc_getAssociatedObject(self, &MosaicViewTrackingAreasKey);
    if (areas == nil) {
        areas = [NSMutableArray array];
        objc_setAssociatedObject(self, &MosaicViewTrackingAreasKey, areas,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (![areas containsObject:trackingArea]) {
        [areas addObject:trackingArea];
    }
}

- (void)removeTrackingArea:(NSTrackingArea*)trackingArea {
    NSMutableArray* areas = objc_getAssociatedObject(self, &MosaicViewTrackingAreasKey);
    [areas removeObjectIdenticalTo:trackingArea];
}

- (NSArray<NSTrackingArea*>*)trackingAreas {
    NSArray* areas = objc_getAssociatedObject(self, &MosaicViewTrackingAreasKey);
    return areas != nil ? [areas copy] : @[];
}

- (void)registerForDraggedTypes:(NSArray*)types {
    NSArray* normalized = [types isKindOfClass:NSArray.class] ? [types copy] : @[];
    objc_setAssociatedObject(self, &MosaicViewDraggedTypesKey, normalized,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (NSArray*)registeredDraggedTypes {
    NSArray* types = objc_getAssociatedObject(self, &MosaicViewDraggedTypesKey);
    return types != nil ? [types copy] : @[];
}

- (void)setPostsFrameChangedNotifications:(BOOL)postsFrameChangedNotifications {
    objc_setAssociatedObject(self, &MosaicViewPostsFrameChangedNotificationsKey,
                             @(postsFrameChangedNotifications),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)postsFrameChangedNotifications {
    NSNumber* value = objc_getAssociatedObject(
        self, &MosaicViewPostsFrameChangedNotificationsKey);
    return value != nil ? value.boolValue : NO;
}

- (void)displayIfNeeded {
    if (self.layer != nil && [self.layer respondsToSelector:@selector(displayIfNeeded)]) {
        ((void (*)(id, SEL))objc_msgSend)(self.layer, @selector(displayIfNeeded));
    }
}
- (void)interpretKeyEvents:(NSArray*)events {
    for (id event in events) {
        NSString* characters = [event respondsToSelector:@selector(characters)]
            ? [event valueForKey:@"characters"] : nil;
        if (characters.length > 0 && [self respondsToSelector:
                                      @selector(insertText:replacementRange:)]) {
            [self insertText:characters replacementRange:NSMakeRange(NSNotFound, 0)];
        }
    }
}
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)string;
    (void)replacementRange;
}
@end

@interface NSTextField : NSView
@property(nonatomic, copy) NSString* stringValue;
@property(nonatomic, assign) NSUInteger alignment;
+ (instancetype)labelWithString:(NSString*)string;
@end

@implementation NSTextField
+ (instancetype)labelWithString:(NSString*)string {
    NSTextField* field = [[self alloc] initWithFrame:CGRectZero];
    field.stringValue = string;
    return field;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"label",
        @"text": self.stringValue ?: @"",
        @"alignment": @(self.alignment),
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}
@end

@interface NSButton : NSView
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) id target;
@property(nonatomic, assign) SEL action;
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action;
- (void)performClick:(id)sender;
@end

@implementation NSButton
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action {
    NSButton* button = [[self alloc] initWithFrame:CGRectZero];
    button.title = title;
    button.target = target;
    button.action = action;
    return button;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"button",
        @"text": self.title ?: @"",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)performClick:(id)sender {
    if (self.target != nil && self.action != NULL &&
        [self.target respondsToSelector:self.action]) {
        ((void (*)(id, SEL, id))objc_msgSend)(self.target, self.action, self);
    }
}
@end

@interface NSWindow : NSResponder
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) NSView* contentView;
@property(nonatomic, assign) CGRect contentRect;
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign) BOOL releasedWhenClosed;
@property(nonatomic, assign, getter=isVisible) BOOL visible;
@property(nonatomic, assign, getter=isKeyWindow) BOOL keyWindow;
@property(nonatomic, assign, getter=isMainWindow) BOOL mainWindow;
@property(nonatomic, assign) NSWindowStyleMask styleMask;
@property(nonatomic, strong) id screen;
@property(nonatomic, strong) id colorSpace;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen
                      platformWindow:(id)platformWindow;
- (void)center;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)makeKeyWindow;
- (void)orderFrontRegardless;
- (void)orderFront:(id)sender;
- (void)orderBack:(id)sender;
- (void)setFrame:(CGRect)frame display:(BOOL)display;
- (void)setFrame:(CGRect)frame display:(BOOL)display animate:(BOOL)animate;
- (CGFloat)backingScaleFactor;
- (CGRect)contentRectForFrameRect:(CGRect)frameRect;
- (CGRect)frameRectForContentRect:(CGRect)contentRect;
- (CGRect)frameRectForContentRect:(CGRect)contentRect
                         styleMask:(NSWindowStyleMask)styleMask;
- (CGRect)convertRectToBacking:(CGRect)rect;
- (CGRect)convertRectToScreen:(CGRect)rect;
- (CGRect)convertRectFromScreen:(CGRect)rect;
- (BOOL)isMiniaturized;
- (BOOL)isZoomed;
- (void)orderOut:(id)sender;
- (void)setVisible:(BOOL)visible;
- (void)setIsVisible:(BOOL)visible;
- (void)setViewsNeedDisplay:(BOOL)needsDisplay;
- (void)setDelegate:(id)delegate;
- (id)delegate;
- (void)setRestorable:(BOOL)restorable;
- (BOOL)isRestorable;
- (void)setLevel:(NSInteger)level;
- (NSInteger)level;
- (void)setTabbingMode:(NSInteger)tabbingMode;
- (NSInteger)tabbingMode;
- (void)setHidesOnDeactivate:(BOOL)hidesOnDeactivate;
- (BOOL)hidesOnDeactivate;
- (void)setCollectionBehavior:(NSUInteger)collectionBehavior;
- (NSUInteger)collectionBehavior;
- (void)setTitlebarAppearsTransparent:(BOOL)transparent;
- (BOOL)titlebarAppearsTransparent;
- (void)setAlphaValue:(CGFloat)alphaValue;
- (CGFloat)alphaValue;
- (void)setContentMinSize:(CGSize)size;
- (void)setContentMaxSize:(CGSize)size;
- (void)setDocumentEdited:(BOOL)documentEdited;
- (BOOL)isDocumentEdited;
- (void)setExcludedFromWindowsMenu:(BOOL)excluded;
- (BOOL)isExcludedFromWindowsMenu;
- (void)setHasShadow:(BOOL)hasShadow;
- (BOOL)hasShadow;
- (void)setIgnoresMouseEvents:(BOOL)ignoresMouseEvents;
- (BOOL)ignoresMouseEvents;
- (void)setAcceptsMouseMovedEvents:(BOOL)acceptsMouseMovedEvents;
- (BOOL)acceptsMouseMovedEvents;
- (void)setResizeIncrements:(CGSize)size;
- (void)setTitleWithRepresentedFilename:(NSString*)filename;
- (id)standardWindowButton:(NSInteger)buttonType;
- (void)invalidateCursorRectsForView:(NSView*)view;
- (CGPoint)mouseLocationOutsideOfEventStream;
- (void)close;
@end

@implementation NSWindow
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred {
    (void)styleMask;
    (void)backingStoreType;
    (void)deferred;
    self = [super init];
    if (self) {
        _contentRect = contentRect;
        _frame = contentRect;
        _contentView = [[NSView alloc] initWithFrame:contentRect];
        Class screenClass = NSClassFromString(@"NSScreen");
        _screen = screenClass != Nil
            ? ((id (*)(id, SEL))objc_msgSend)(screenClass,
                                               sel_registerName("mainScreen"))
            : nil;
        _contentView.nextResponder = self;
        MosaicEventView = _contentView;
        MosaicEventWindow = self;
        MosaicViews = [NSMutableArray array];
        MosaicWindowState = [@{
            @"visible": @NO,
            @"title": @"macOS guest",
            @"width": @(contentRect.size.width),
            @"height": @(contentRect.size.height),
        } mutableCopy];
    }
    return self;
}

- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen {
    (void)screen;
    return [self initWithContentRect:contentRect
                           styleMask:styleMask
                             backing:backingStoreType
                               defer:deferred];
}

- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen
                      platformWindow:(id)platformWindow {
    (void)screen;
    (void)platformWindow;
    return [self initWithContentRect:contentRect
                           styleMask:styleMask
                             backing:backingStoreType
                               defer:deferred];
}

- (void)setTitle:(NSString*)title {
    _title = [title copy];
    MosaicWindowState[@"title"] = _title ?: @"macOS guest";
    MosaicPublishUI();
}

- (void)setContentView:(NSView*)contentView {
    _contentView = contentView;
    _contentView.nextResponder = self;
    MosaicEventView = contentView;
    MosaicEventWindow = self;
    // GLFWContentView is initialized with `init` (like the real AppKit
    // subclass) and therefore starts with a zero frame.  NSWindow normally
    // resizes it to the current content area when it is attached; mirror that
    // behaviour so glfwGetFramebufferSizeCocoa observes the requested size.
    if (contentView != nil &&
        (contentView.frame.size.width <= 0 || contentView.frame.size.height <= 0)) {
        contentView.frame = CGRectMake(0, 0, _contentRect.size.width, _contentRect.size.height);
    }
    MosaicViews = [NSMutableArray array];
    if (contentView != nil) {
        [MosaicViews addObject:[contentView mosaicDescription]];
        // AppKit invalidates the newly attached content view. Qt's
        // QCALayerBackingStore relies on that first display callback to send
        // the initial expose event and flush its IOSurface front buffer.
        [contentView setNeedsDisplay:YES];
    }
    MosaicPublishUI();
}

- (void)setFrame:(CGRect)frame display:(BOOL)display {
    (void)display;
    _frame = frame;
    _contentRect = frame;
    self.contentView.frame = CGRectMake(0, 0, frame.size.width, frame.size.height);
    MosaicWindowState[@"width"] = @(frame.size.width);
    MosaicWindowState[@"height"] = @(frame.size.height);
    MosaicPublishUI();
}

- (CGFloat)backingScaleFactor {
    return 1.0;
}

- (CGRect)contentRectForFrameRect:(CGRect)frameRect {
    return frameRect;
}

- (CGRect)frameRectForContentRect:(CGRect)contentRect {
    return contentRect;
}

- (CGRect)frameRectForContentRect:(CGRect)contentRect
                         styleMask:(NSWindowStyleMask)styleMask {
    (void)styleMask;
    return contentRect;
}

- (CGRect)convertRectToBacking:(CGRect)rect {
    return rect;
}

- (CGRect)convertRectToScreen:(CGRect)rect { return rect; }
- (CGRect)convertRectFromScreen:(CGRect)rect { return rect; }
- (BOOL)isMiniaturized { return NO; }
- (BOOL)isZoomed { return NO; }

- (id)screen {
    if (_screen != nil) {
        return _screen;
    }
    Class screenClass = NSClassFromString(@"NSScreen");
    return screenClass != Nil
        ? ((id (*)(id, SEL))objc_msgSend)(screenClass,
                                           sel_registerName("mainScreen"))
        : nil;
}

- (void)center {}

- (void)makeKeyAndOrderFront:(id)sender {
    (void)sender;
    if (self.nextResponder == nil) {
        self.nextResponder = NSApp;
    }
    MosaicWindowState[@"visible"] = @YES;
    self.visible = YES;
    self.keyWindow = YES;
    self.mainWindow = YES;
    MosaicPublishUI();
    // Real AppKit emits these notifications after the window enters the
    // ordered/visible state. Qt's QNSView listens to the order notification
    // to request its first layer display; the iOS compatibility window has
    // no AppKit compositor that would emit it for us.
    MosaicPostWindowNotification(@"NSWindowDidBecomeKeyNotification", self);
    MosaicPostWindowNotification(@"NSWindowDidBecomeMainNotification", self);
    MosaicPostWindowNotification(@"NSWindowDidOrderOnScreenAndFinishAnimatingNotification", self);
}

- (void)makeKeyWindow {
    [self makeKeyAndOrderFront:nil];
}

- (void)orderFrontRegardless {
    [self makeKeyAndOrderFront:nil];
}

- (void)orderFront:(id)sender {
    [self makeKeyAndOrderFront:sender];
}

- (void)orderBack:(id)sender {
    (void)sender;
}

- (void)setFrame:(CGRect)frame display:(BOOL)display animate:(BOOL)animate {
    (void)animate;
    [self setFrame:frame display:display];
}

- (void)orderOut:(id)sender {
    (void)sender;
    MosaicWindowState[@"visible"] = @NO;
    self.visible = NO;
    self.keyWindow = NO;
    self.mainWindow = NO;
    MosaicPublishUI();
    MosaicPostWindowNotification(@"NSWindowDidResignKeyNotification", self);
    MosaicPostWindowNotification(@"NSWindowDidOrderOffScreenNotification", self);
}

- (void)setVisible:(BOOL)visible {
    _visible = visible;
    if (MosaicWindowState != nil) {
        MosaicWindowState[@"visible"] = @(visible);
        MosaicPublishUI();
    }
}

- (void)setIsVisible:(BOOL)visible {
    [self setVisible:visible];
}

- (void)setViewsNeedDisplay:(BOOL)needsDisplay {
    // Qt calls this on the Cocoa window from QCALayerBackingStore::flush,
    // immediately before it swaps the completed IOSurface into the front
    // slot. Preserve that caller frame so the layer surface can copy the
    // completed raster even though the guest window is not attached to a
    // host-owned on-screen Core Animation tree.
    if (needsDisplay && self.contentView.layer != nil) {
        MosaicCaptureQtBackingStoreFromAppKitCallback(
            (CALayer*)self.contentView.layer,
            __builtin_frame_address(1),
            __builtin_return_address(0));
    }
    [self.contentView setNeedsDisplay:needsDisplay];
}

- (void)setDelegate:(id)delegate {
    // QNSPanel assigns a Cocoa delegate while constructing modal Qt dialogs.
    // Keep the association non-owning, matching AppKit's delegate contract;
    // the iOS presenter does not need desktop window callbacks.
    objc_setAssociatedObject(self, &MosaicWindowDelegateKey, delegate,
                             OBJC_ASSOCIATION_ASSIGN);
}

- (id)delegate {
    return objc_getAssociatedObject(self, &MosaicWindowDelegateKey);
}

- (void)setRestorable:(BOOL)restorable {
    objc_setAssociatedObject(self, &MosaicWindowRestorableKey, @(restorable),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)isRestorable {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowRestorableKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setLevel:(NSInteger)level {
    // Window levels have no UIKit equivalent in the guest surface, but Qt
    // uses the value while creating panels. Keep the ABI and state coherent.
    objc_setAssociatedObject(self, &MosaicWindowLevelKey, @(level),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (NSInteger)level {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowLevelKey);
    return value != nil ? value.integerValue : 0;
}

- (void)setTabbingMode:(NSInteger)tabbingMode {
    objc_setAssociatedObject(self, &MosaicWindowTabbingModeKey, @(tabbingMode),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (NSInteger)tabbingMode {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowTabbingModeKey);
    return value != nil ? value.integerValue : 0;
}

- (void)setHidesOnDeactivate:(BOOL)hidesOnDeactivate {
    objc_setAssociatedObject(self, &MosaicWindowHidesOnDeactivateKey,
                             @(hidesOnDeactivate), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)hidesOnDeactivate {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowHidesOnDeactivateKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setCollectionBehavior:(NSUInteger)collectionBehavior {
    objc_setAssociatedObject(self, &MosaicWindowCollectionBehaviorKey,
                             @(collectionBehavior), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (NSUInteger)collectionBehavior {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowCollectionBehaviorKey);
    return value != nil ? value.unsignedIntegerValue : 0;
}

- (void)setTitlebarAppearsTransparent:(BOOL)transparent {
    objc_setAssociatedObject(self, &MosaicWindowTitlebarTransparentKey, @(transparent),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)titlebarAppearsTransparent {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowTitlebarTransparentKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setAlphaValue:(CGFloat)alphaValue {
    objc_setAssociatedObject(self, &MosaicWindowAlphaValueKey, @(alphaValue),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (CGFloat)alphaValue {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowAlphaValueKey);
    return value != nil ? value.doubleValue : 1.0;
}

- (void)setContentMinSize:(CGSize)size { (void)size; }
- (void)setContentMaxSize:(CGSize)size { (void)size; }

- (void)setDocumentEdited:(BOOL)documentEdited {
    objc_setAssociatedObject(self, &MosaicWindowDocumentEditedKey, @(documentEdited),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)isDocumentEdited {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowDocumentEditedKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setExcludedFromWindowsMenu:(BOOL)excluded {
    objc_setAssociatedObject(self, &MosaicWindowExcludedFromWindowsMenuKey, @(excluded),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)isExcludedFromWindowsMenu {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowExcludedFromWindowsMenuKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setHasShadow:(BOOL)hasShadow {
    objc_setAssociatedObject(self, &MosaicWindowHasShadowKey, @(hasShadow),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)hasShadow {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowHasShadowKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setIgnoresMouseEvents:(BOOL)ignoresMouseEvents {
    objc_setAssociatedObject(self, &MosaicWindowIgnoresMouseEventsKey, @(ignoresMouseEvents),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)ignoresMouseEvents {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowIgnoresMouseEventsKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setAcceptsMouseMovedEvents:(BOOL)acceptsMouseMovedEvents {
    objc_setAssociatedObject(self, &MosaicWindowAcceptsMouseMovedEventsKey,
                             @(acceptsMouseMovedEvents), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)acceptsMouseMovedEvents {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicWindowAcceptsMouseMovedEventsKey);
    return value != nil ? value.boolValue : NO;
}

- (void)setResizeIncrements:(CGSize)size { (void)size; }
- (void)setTitleWithRepresentedFilename:(NSString*)filename { self.title = filename; }
- (id)standardWindowButton:(NSInteger)buttonType {
    // Native title-bar buttons have no UIKit counterpart. Returning nil is
    // the AppKit-compatible way to indicate that a requested standard
    // button is unavailable, and keeps Qt's optional button customization
    // path harmless on the iOS presenter.
    (void)buttonType;
    return nil;
}
- (void)invalidateCursorRectsForView:(NSView*)view { (void)view; }
- (CGPoint)mouseLocationOutsideOfEventStream {
    return [NSEvent mouseLocationOutsideOfEventStream];
}
- (void)close { [self orderOut:nil]; }
@end

// Chromium normally owns its top-level window through NSWindowController.
// Keeping a real controller object (instead of the generic nil-returning stub)
// lets the browser reach makeKeyAndOrderFront: and therefore the UIKit guest
// surface. The controller intentionally has no native window ownership: the
// NSWindow bridge above remains the source of truth for snapshots.
@interface NSWindowController : NSResponder
@property(nonatomic, strong) NSWindow* window;
- (instancetype)initWithWindow:(NSWindow*)window;
- (void)showWindow:(id)sender;
- (void)windowDidLoad;
@end

@implementation NSWindowController
- (instancetype)initWithWindow:(NSWindow*)window {
    self = [super init];
    if (self) {
        _window = window;
        if (_window != nil) {
            _window.nextResponder = self;
        }
        self.nextResponder = NSApp;
        [self windowDidLoad];
    }
    return self;
}

- (void)showWindow:(id)sender {
    (void)sender;
    [self.window makeKeyAndOrderFront:self];
}

- (void)windowDidLoad {}
@end


@interface NSApplication : NSResponder
{
    id _appearance;
    id _applicationIconImage;
    BOOL _active;
    BOOL _didFinishLaunching;
}
@property(nonatomic, strong) id<NSApplicationDelegate> delegate;
+ (instancetype)sharedApplication;
- (void)run;
- (void)finishLaunching;
- (void)stop:(id)sender;
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart;
- (void)activateIgnoringOtherApps:(BOOL)flag;
- (BOOL)setActivationPolicy:(NSInteger)activationPolicy;
- (BOOL)isRunning;
- (BOOL)isActive;
- (void)setMenu:(NSMenu*)menu;
- (NSMenu*)menu;
- (void)setMainMenu:(NSMenu*)menu;
- (NSMenu*)mainMenu;
- (void)setWindowsMenu:(NSMenu*)menu;
- (NSMenu*)windowsMenu;
- (void)setServicesMenu:(NSMenu*)menu;
- (NSMenu*)servicesMenu;
- (void)setAppearance:(id)appearance;
- (id)effectiveAppearance;
- (void)setApplicationIconImage:(id)image;
- (id)applicationIconImage;
- (NSArray*)windows;
- (NSEvent*)currentEvent;
- (BOOL)isFullKeyboardAccessEnabled;
- (void)terminate:(id)sender;
- (id)beginModalSessionForWindow:(NSWindow*)window;
- (NSInteger)runModalSession:(id)session;
- (void)endModalSession:(id)session;
- (NSInteger)runModalForWindow:(NSWindow*)window;
- (void)stopModal;
- (void)abortModal;
@end


@implementation NSApplication
+ (instancetype)sharedApplication {
    MosaicTraceAppKit("sharedApplication", self, _cmd);
    static NSApplication* application;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        application = [[self alloc] init];
        NSApp = application;
    });
    return application;
}

- (void)run {
    MosaicApplicationRunning = YES;
    [self finishLaunching];
    // AppKit's run method does not return until the application is stopped.
    // Returning immediately made Chromium's launcher exit before its browser
    // window and renderer could initialize. Pump the current thread's run loop
    // so timers, dispatch-main callbacks and Cocoa notifications continue to
    // work while the guest is attached to the runner.
    while (MosaicApplicationRunning) {
        @autoreleasepool {
            MosaicPollInputEvents();
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                     beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
    }
}

- (void)finishLaunching {
    if (_didFinishLaunching) return;
    _didFinishLaunching = YES;
    _active = YES;
    if ([self.delegate respondsToSelector:@selector(applicationDidFinishLaunching:)]) {
        [self.delegate applicationDidFinishLaunching:nil];
    }
}

- (void)stop:(id)sender { (void)sender; MosaicApplicationRunning = NO; _active = NO; }
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart {
    (void)atStart;
    [self sendEvent:event];
}
- (void)sendEvent:(NSEvent*)event {
    if (event == nil || MosaicEventView == nil) {
        return;
    }
    SEL selector = NULL;
    switch (event.type) {
        case NSEventTypeLeftMouseDown: selector = @selector(mouseDown:); break;
        case NSEventTypeLeftMouseUp: selector = @selector(mouseUp:); break;
        case NSEventTypeRightMouseDown: selector = @selector(rightMouseDown:); break;
        case NSEventTypeRightMouseUp: selector = @selector(rightMouseUp:); break;
        case NSEventTypeMouseMoved: selector = @selector(mouseMoved:); break;
        case NSEventTypeLeftMouseDragged: selector = @selector(mouseDragged:); break;
        case NSEventTypeRightMouseDragged: selector = @selector(rightMouseDragged:); break;
        case NSEventTypeOtherMouseDown: selector = @selector(otherMouseDown:); break;
        case NSEventTypeOtherMouseUp: selector = @selector(otherMouseUp:); break;
        case NSEventTypeOtherMouseDragged: selector = @selector(otherMouseDragged:); break;
        case NSEventTypeScrollWheel: selector = @selector(scrollWheel:); break;
        case NSEventTypeKeyDown: selector = @selector(keyDown:); break;
        case NSEventTypeKeyUp: selector = @selector(keyUp:); break;
        case NSEventTypeFlagsChanged: selector = @selector(flagsChanged:); break;
        default: break;
    }
    if (selector != NULL && [MosaicEventView respondsToSelector:selector]) {
        typedef void (*EventMessage)(id, SEL, id);
        ((EventMessage)objc_msgSend)(MosaicEventView, selector, event);
    }
}
- (NSEvent*)nextEventMatchingMask:(NSUInteger)mask
                         untilDate:(NSDate*)expiration
                            inMode:(NSString*)mode
                           dequeue:(BOOL)dequeue {
    (void)mask;
    (void)expiration;
    (void)mode;
    (void)dequeue;
    return nil;
}
- (void)activateIgnoringOtherApps:(BOOL)flag { _active = flag; }
- (BOOL)setActivationPolicy:(NSInteger)activationPolicy {
    (void)activationPolicy;
    return YES;
}
- (BOOL)isRunning { return MosaicApplicationRunning; }
- (BOOL)isActive { return _active; }
- (id)beginModalSessionForWindow:(NSWindow*)window {
    // Qt's Cocoa event dispatcher expects a non-null opaque session token.
    // The compatibility window itself is stable for the lifetime of the
    // nested event loop and is sufficient as that token.
    if (window != nil) {
        [window setVisible:YES];
    }
    return window ?: self;
}
- (NSInteger)runModalSession:(id)session {
    (void)session;
    // NSRunContinuesResponse. Qt owns the surrounding event loop; returning
    // Continue lets it pump without entering a second recursive loop here.
    return -1002;
}
- (void)endModalSession:(id)session { (void)session; }
- (NSInteger)runModalForWindow:(NSWindow*)window {
    id session = [self beginModalSessionForWindow:window];
    (void)[self runModalSession:session];
    return -1000; // NSRunStoppedResponse
}
- (void)stopModal { }
- (void)abortModal { }
- (void)setMenu:(NSMenu*)menu {
    objc_setAssociatedObject(self, &MosaicApplicationMenuKey, menu,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSMenu*)menu {
    return objc_getAssociatedObject(self, &MosaicApplicationMenuKey);
}
- (void)setMainMenu:(NSMenu*)menu { [self setMenu:menu]; }
- (NSMenu*)mainMenu { return [self menu]; }
- (void)setWindowsMenu:(NSMenu*)menu {
    objc_setAssociatedObject(self, &MosaicApplicationWindowsMenuKey, menu,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSMenu*)windowsMenu {
    return objc_getAssociatedObject(self, &MosaicApplicationWindowsMenuKey);
}
- (void)setServicesMenu:(NSMenu*)menu {
    // Qt's Cocoa menu loader installs the services menu even though iOS has
    // no equivalent system services registry. Preserve the typed AppKit ABI
    // and retain the value so subsequent reads remain coherent.
    objc_setAssociatedObject(self, &MosaicApplicationServicesMenuKey, menu,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSMenu*)servicesMenu {
    return objc_getAssociatedObject(self, &MosaicApplicationServicesMenuKey);
}
- (void)setAppearance:(id)appearance { _appearance = appearance; }
- (id)effectiveAppearance { return _appearance ?: [NSAppearance currentAppearance]; }
- (void)setApplicationIconImage:(id)image { _applicationIconImage = image; }
- (id)applicationIconImage { return _applicationIconImage; }
- (NSArray*)windows {
    return MosaicEventWindow != nil ? @[MosaicEventWindow] : @[];
}
- (NSEvent*)currentEvent { return nil; }
- (BOOL)isFullKeyboardAccessEnabled { return NO; }
- (void)terminate:(id)sender { [self stop:sender]; }
@end
