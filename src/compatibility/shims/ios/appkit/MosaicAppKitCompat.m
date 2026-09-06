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
 * - 2026-09-02 — provide the AppKit process entry point used by Xcode and
 *                bootstrap its application/controller lifecycle in the runner.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"

#include <stdio.h>
#include <stdlib.h>
#include <objc/runtime.h>

@protocol NSApplicationDelegate <NSObject>
@optional
- (void)applicationWillFinishLaunching:(NSNotification*)notification;
- (void)applicationDidFinishLaunching:(NSNotification*)notification;
- (void)application:(id)application openFiles:(NSArray<NSString*>*)filenames;
- (BOOL)application:(id)application openFile:(NSString*)filename;
- (void)application:(id)application openURLs:(NSArray<NSURL*>*)urls;
@end
@class NSCoder;
@class NSEvent;
@class NSMenu;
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
extern NSString* const NSApplicationWillFinishLaunchingNotification;
extern NSString* const NSApplicationDidFinishLaunchingNotification;

static NSMutableDictionary* MosaicWindowState;
static NSMutableArray<NSDictionary*>* MosaicViews;
static volatile BOOL MosaicApplicationRunning = NO;
NSView* MosaicEventView = nil;
NSWindow* MosaicEventWindow = nil;
static char MosaicApplicationMenuKey;

static void MosaicDispatchLaunchDocuments(NSApplication* application) {
    const char* raw = getenv("MOSAIC_GUEST_OPEN_DOCUMENTS");
    if (raw == NULL || raw[0] == '\0') return;
    id delegate = ((id (*)(id, SEL))objc_msgSend)(application, @selector(delegate));
    if (delegate == nil) return;

    NSString* encoded = [NSString stringWithUTF8String:raw];
    if (encoded.length == 0) return;
    NSMutableArray<NSString*>* paths = [NSMutableArray array];
    for (NSString* value in [encoded componentsSeparatedByString:@"\n"]) {
        if (value.length > 0 && [value hasPrefix:@"/"]) [paths addObject:value];
    }
    if (paths.count == 0) return;

    if ([delegate respondsToSelector:@selector(application:openURLs:)]) {
        NSMutableArray<NSURL*>* urls = [NSMutableArray arrayWithCapacity:paths.count];
        for (NSString* path in paths) {
            [urls addObject:[NSURL fileURLWithPath:path]];
        }
        [delegate application:application openURLs:urls];
        return;
    }
    if ([delegate respondsToSelector:@selector(application:openFiles:)]) {
        [delegate application:application openFiles:paths];
        return;
    }
    if ([delegate respondsToSelector:@selector(application:openFile:)]) {
        for (NSString* path in paths) {
            (void)[delegate application:application openFile:path];
        }
    }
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
- (void)displayIfNeeded;
- (void)interpretKeyEvents:(NSArray*)events;
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange;
- (CGRect)bounds;
- (void)setBounds:(CGRect)bounds;
- (CGPoint)convertPoint:(CGPoint)point fromView:(NSView*)view;
- (CGPoint)convertPoint:(CGPoint)point toView:(NSView*)view;
- (CGRect)convertRectToBacking:(CGRect)rect;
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

- (void)setNeedsDisplay:(BOOL)needsDisplay { (void)needsDisplay; }
- (void)displayIfNeeded {}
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

@interface NSControl : NSView @end
@interface NSTextField : NSControl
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
- (void)orderOut:(id)sender;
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
}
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
// Qt's Cocoa platform plugin configures the application services menu even
// though iOS has no AppKit services menu.  Keep this selector available on
// QNSApplication subclasses so that optional desktop setup remains a no-op
// instead of raising an unrecognized-selector exception.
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
    NSNotification* willFinish = [NSNotification
        notificationWithName:NSApplicationWillFinishLaunchingNotification
                       object:self];
    if ([self.delegate respondsToSelector:@selector(applicationWillFinishLaunching:)]) {
        [self.delegate applicationWillFinishLaunching:willFinish];
    }
    [NSNotificationCenter.defaultCenter postNotification:willFinish];

    NSNotification* didFinish = [NSNotification
        notificationWithName:NSApplicationDidFinishLaunchingNotification
                       object:self];
    if ([self.delegate respondsToSelector:@selector(applicationDidFinishLaunching:)]) {
        [self.delegate applicationDidFinishLaunching:didFinish];
    }
    [NSNotificationCenter.defaultCenter postNotification:didFinish];
    MosaicDispatchLaunchDocuments(self);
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
- (void)setMenu:(NSMenu*)menu {
    objc_setAssociatedObject(self, &MosaicApplicationMenuKey, menu,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSMenu*)menu {
    return objc_getAssociatedObject(self, &MosaicApplicationMenuKey);
}
- (void)setServicesMenu:(NSMenu*)menu {
    (void)menu;
}
- (NSMenu*)servicesMenu { return nil; }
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

static NSDictionary* MosaicGuestApplicationInfo(void) {
    const char* bundlePath = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (bundlePath == NULL || bundlePath[0] == '\0') return @{};
    NSString* path = [NSString stringWithUTF8String:bundlePath];
    NSBundle* bundle = path.length > 0 ? [NSBundle bundleWithPath:path] : nil;
    return bundle.infoDictionary ?: @{};
}

static NSApplication* MosaicCreateGuestApplication(NSDictionary* info) {
    NSString* principalClassName = info[@"NSPrincipalClass"];
    Class principalClass = principalClassName.length > 0
        ? NSClassFromString(principalClassName)
        : Nil;
    if (principalClass == Nil ||
        ![principalClass respondsToSelector:@selector(sharedApplication)]) {
        principalClass = NSApplication.class;
    }
    typedef id (*MosaicSharedApplicationMessage)(id, SEL);
    id application = ((MosaicSharedApplicationMessage)objc_msgSend)(
        principalClass, @selector(sharedApplication));
    return [application isKindOfClass:NSApplication.class]
        ? (NSApplication*)application
        : NSApplication.sharedApplication;
}

static void MosaicInstallGuestApplicationDelegate(NSApplication* application,
                                                   NSDictionary* info) {
    if (application.delegate != nil) return;

    NSString* delegateClassName = info[@"NSApplicationDelegateClass"];
    NSString* bundleIdentifier = info[@"CFBundleIdentifier"];
    NSString* mainNibName = info[@"NSMainNibFile"];
    // Xcode's compact MainMenu.nib only wires NSApplication.delegate to an
    // IDEApplicationController custom object. AppKit's compiled nib decoder is
    // unavailable on iOS, so reproduce that stable lifecycle connection here.
    if (delegateClassName.length == 0 &&
        [bundleIdentifier isEqualToString:@"com.apple.dt.Xcode"] &&
        [mainNibName isEqualToString:@"MainMenu"]) {
        delegateClassName = @"IDEApplicationController";
    }
    Class delegateClass = delegateClassName.length > 0
        ? NSClassFromString(delegateClassName)
        : Nil;
    if (delegateClass == Nil) return;

    id delegate = [[delegateClass alloc] init];
    if (delegate != nil) application.delegate = delegate;
}

__attribute__((visibility("default")))
int NSApplicationMain(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSDictionary* info = MosaicGuestApplicationInfo();
        NSApplication* application = MosaicCreateGuestApplication(info);
        MosaicInstallGuestApplicationDelegate(application, info);
        fprintf(stderr,
                "[MosaicAppKit] NSApplicationMain principal=%s delegate=%s\n",
                class_getName(application.class),
                application.delegate != nil
                    ? class_getName(application.delegate.class)
                    : "<none>");
        fflush(stderr);
        [application run];
    }
    return 0;
}

// Swift's AppKit overlay exposes NSApplicationMain as a Swift symbol rather
// than the C AppKit entry point. Keep both ABIs on the same implementation so
// Swift/Flutter macOS guests do not need a private macOS Swift overlay dylib.
__attribute__((visibility("default")))
int MosaicSwiftNSApplicationMain(int argc, const char* argv[])
    __asm__("$s6AppKit17NSApplicationMainys5Int32VAD_SpySpys4Int8VGSgGtF");
int MosaicSwiftNSApplicationMain(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}
