/*
 * Mosaic — AppKit to WindowServer metadata bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: publishes NSWindow lifecycle/geometry through Mosaic's existing
 * guest-window metadata record. No pixels are produced here: surfaceID=0 keeps
 * AppKit windows metadata-only while QPA and other pixel producers continue to
 * use the same host parser and WindowServer instance.
 *
 * The historical wire marker contains "QT" because QPA introduced protocol
 * v1. Its semantics are guest-neutral; retaining the marker avoids adding a
 * second parser or transport solely for AppKit/Hosted WebKit.
 *
 * Changelog:
 * - 2026-09-01: notify native child providers after NSWindow content attachment.
 * - 2026-09-01: initial metadata-only NSWindow publication for native child views.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

@interface NSView : NSObject
@property(nonatomic, copy) NSArray* subviews;
@end

@interface NSWindow : NSObject
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isVisible) BOOL visible;
@property(nonatomic, strong) NSView* contentView;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSUInteger)styleMask
                            backing:(NSUInteger)backingStoreType
                              defer:(BOOL)deferred;
- (void)setContentView:(NSView*)contentView;
- (void)setFrame:(CGRect)frame display:(BOOL)display;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)orderOut:(id)sender;
- (void)close;
@end

static char MosaicAppKitWindowServerZOrderKey;
static char MosaicAppKitWindowServerAliveKey;
static uint64_t MosaicAppKitWindowServerNextZOrder = 1;

static NSString* MosaicAppKitWindowServerInputKey(void) {
    const char* raw = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = raw != NULL ? [NSString stringWithUTF8String:raw] : nil;
    if (key.length == 0 || key.length > 160) return nil;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    if ([key rangeOfCharacterFromSet:allowed.invertedSet].location != NSNotFound) return nil;
    return key;
}

static CGRect MosaicAppKitWindowServerScreenFrame(void) {
    Class screenClass = NSClassFromString(@"NSScreen");
    SEL mainSelector = sel_registerName("mainScreen");
    id screen = screenClass != Nil && [screenClass respondsToSelector:mainSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(screenClass, mainSelector)
        : nil;
    SEL frameSelector = sel_registerName("frame");
    if (screen == nil || ![screen respondsToSelector:frameSelector]) return CGRectZero;
    return ((CGRect (*)(id, SEL))objc_msgSend)(screen, frameSelector);
}

static uint64_t MosaicAppKitWindowServerZOrder(NSWindow* window) {
    NSNumber* value = objc_getAssociatedObject(window, &MosaicAppKitWindowServerZOrderKey);
    return value != nil ? value.unsignedLongLongValue : 0;
}

static void MosaicAppKitWindowServerSetZOrder(NSWindow* window, uint64_t value) {
    objc_setAssociatedObject(window, &MosaicAppKitWindowServerZOrderKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static BOOL MosaicAppKitWindowServerAlive(NSWindow* window) {
    NSNumber* value = objc_getAssociatedObject(window, &MosaicAppKitWindowServerAliveKey);
    return value == nil ? YES : value.boolValue;
}

static void MosaicAppKitWindowServerSetAlive(NSWindow* window, BOOL alive) {
    objc_setAssociatedObject(window, &MosaicAppKitWindowServerAliveKey, @(alive),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static void MosaicAppKitWindowServerPublish(NSWindow* window) {
    if (window == nil) return;
    NSString* inputKey = MosaicAppKitWindowServerInputKey();
    if (inputKey.length == 0) return;

    const CGRect frame = window.frame;
    const CGRect screen = MosaicAppKitWindowServerScreenFrame();
    if (!isfinite(frame.origin.x) || !isfinite(frame.origin.y) ||
        !isfinite(frame.size.width) || !isfinite(frame.size.height) ||
        !isfinite(screen.size.width) || !isfinite(screen.size.height) ||
        screen.size.width <= 0.0 || screen.size.height <= 0.0) return;

    const unsigned long long windowID =
        (unsigned long long)(uintptr_t)(__bridge void*)window;
    if (windowID == 0) return;

    const long long x = llround(frame.origin.x);
    const long long y = llround(frame.origin.y);
    const long long width = MAX(1LL, llround(frame.size.width));
    const long long height = MAX(1LL, llround(frame.size.height));
    const long long screenWidth = MAX(1LL, llround(screen.size.width));
    const long long screenHeight = MAX(1LL, llround(screen.size.height));
    const unsigned long long zOrder = MosaicAppKitWindowServerZOrder(window);

    fprintf(stdout,
            "__MOSAIC_QT_WINDOW_SURFACE__0,0,0,%s,%llu,%lld,%lld,%lld,%lld,%llu,%d,%d,%lld,%lld\n",
            inputKey.UTF8String, windowID, x, y, width, height, zOrder,
            window.isVisible ? 1 : 0,
            MosaicAppKitWindowServerAlive(window) ? 1 : 0,
            screenWidth, screenHeight);
    fflush(stdout);
}

static void MosaicAppKitNotifyNativeChildOwnership(id view) {
    if (view == nil) return;
    SEL ownershipSelector = sel_registerName("mosaicPublishWindowOwnership");
    if ([view respondsToSelector:ownershipSelector])
        ((void (*)(id, SEL))objc_msgSend)(view, ownershipSelector);
    SEL subviewsSelector = sel_registerName("subviews");
    NSArray* children = [view respondsToSelector:subviewsSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(view, subviewsSelector)
        : nil;
    if (![children isKindOfClass:NSArray.class]) return;
    for (id child in children) MosaicAppKitNotifyNativeChildOwnership(child);
}

@interface NSWindow (MosaicWindowServerMetadata)
- (instancetype)mosaic_ws_initWithContentRect:(CGRect)contentRect
                                     styleMask:(NSUInteger)styleMask
                                       backing:(NSUInteger)backingStoreType
                                         defer:(BOOL)deferred;
- (void)mosaic_ws_setContentView:(NSView*)contentView;
- (void)mosaic_ws_setFrame:(CGRect)frame display:(BOOL)display;
- (void)mosaic_ws_makeKeyAndOrderFront:(id)sender;
- (void)mosaic_ws_orderOut:(id)sender;
- (void)mosaic_ws_close;
@end

@implementation NSWindow (MosaicWindowServerMetadata)
- (instancetype)mosaic_ws_initWithContentRect:(CGRect)contentRect
                                     styleMask:(NSUInteger)styleMask
                                       backing:(NSUInteger)backingStoreType
                                         defer:(BOOL)deferred {
    NSWindow* window = [self mosaic_ws_initWithContentRect:contentRect
                                                 styleMask:styleMask
                                                   backing:backingStoreType
                                                     defer:deferred];
    if (window != nil) {
        @synchronized ([NSWindow class]) {
            if (MosaicAppKitWindowServerNextZOrder == UINT64_MAX)
                MosaicAppKitWindowServerNextZOrder = 1;
            MosaicAppKitWindowServerSetZOrder(window, MosaicAppKitWindowServerNextZOrder++);
        }
        MosaicAppKitWindowServerSetAlive(window, YES);
        MosaicAppKitWindowServerPublish(window);
    }
    return window;
}

- (void)mosaic_ws_setContentView:(NSView*)contentView {
    [self mosaic_ws_setContentView:contentView];
    MosaicAppKitWindowServerPublish(self);
    // Wry and normal AppKit frequently create child views before attaching the
    // parent as NSWindow.contentView. Resolve native-child ownership only after
    // the responder chain is complete instead of guessing during WKWebView init.
    MosaicAppKitNotifyNativeChildOwnership(contentView);
}

- (void)mosaic_ws_setFrame:(CGRect)frame display:(BOOL)display {
    [self mosaic_ws_setFrame:frame display:display];
    MosaicAppKitWindowServerPublish(self);
}

- (void)mosaic_ws_makeKeyAndOrderFront:(id)sender {
    [self mosaic_ws_makeKeyAndOrderFront:sender];
    @synchronized ([NSWindow class]) {
        if (MosaicAppKitWindowServerNextZOrder == UINT64_MAX)
            MosaicAppKitWindowServerNextZOrder = 1;
        MosaicAppKitWindowServerSetZOrder(self, MosaicAppKitWindowServerNextZOrder++);
    }
    MosaicAppKitWindowServerPublish(self);
}

- (void)mosaic_ws_orderOut:(id)sender {
    [self mosaic_ws_orderOut:sender];
    MosaicAppKitWindowServerPublish(self);
}

- (void)mosaic_ws_close {
    MosaicAppKitWindowServerSetAlive(self, NO);
    [self mosaic_ws_close];
}
@end

static void MosaicAppKitWindowServerExchange(Class cls, SEL original, SEL replacement) {
    Method left = class_getInstanceMethod(cls, original);
    Method right = class_getInstanceMethod(cls, replacement);
    if (left != NULL && right != NULL) method_exchangeImplementations(left, right);
}

__attribute__((constructor))
static void MosaicInstallAppKitWindowServerMetadataBridge(void) {
    Class windowClass = NSClassFromString(@"NSWindow");
    if (windowClass == Nil) return;
    MosaicAppKitWindowServerExchange(
        windowClass,
        sel_registerName("initWithContentRect:styleMask:backing:defer:"),
        @selector(mosaic_ws_initWithContentRect:styleMask:backing:defer:));
    MosaicAppKitWindowServerExchange(
        windowClass, sel_registerName("setContentView:"), @selector(mosaic_ws_setContentView:));
    MosaicAppKitWindowServerExchange(
        windowClass, sel_registerName("setFrame:display:"),
        @selector(mosaic_ws_setFrame:display:));
    MosaicAppKitWindowServerExchange(
        windowClass, sel_registerName("makeKeyAndOrderFront:"),
        @selector(mosaic_ws_makeKeyAndOrderFront:));
    MosaicAppKitWindowServerExchange(
        windowClass, sel_registerName("orderOut:"), @selector(mosaic_ws_orderOut:));
    MosaicAppKitWindowServerExchange(
        windowClass, sel_registerName("close"), @selector(mosaic_ws_close));
}
