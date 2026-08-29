/*
 * Mosaic — Qt Cocoa window compatibility contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-correct NSWindow/NSView selectors exercised by Qt's Cocoa QPA.
 * Changelog:
 * - 2026-08-29 — add the Qt 6.8 window, panel, focus, sizing and modal contract.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>
#import <objc/runtime.h>

// This file is included by MosaicAppKitRuntime.m so it is linked into the
// existing AppKit compatibility framework without adding another Xcode source
// entry.  Keep the declarations local: the concrete compatibility classes are
// implemented by the other AppKit surfaces in this framework.
@interface NSView : NSObject
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isHidden) BOOL hidden;
@end

@interface NSButton : NSView
@end

@interface NSScreen : NSObject
+ (instancetype)mainScreen;
@property(nonatomic, readonly) CGRect frame;
@end

@interface NSWindow : NSObject
@property(nonatomic, strong) NSView* contentView;
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isVisible) BOOL visible;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)orderFront:(id)sender;
- (void)orderOut:(id)sender;
@end

typedef struct {
    CGFloat top;
    CGFloat left;
    CGFloat bottom;
    CGFloat right;
} MosaicAppKitEdgeInsets;

static NSNumber* MosaicQtNumber(id object, const void* key, NSNumber* fallback) {
    NSNumber* number = objc_getAssociatedObject(object, key);
    return number ?: fallback;
}

static void MosaicQtSetNumber(id object, const void* key, NSNumber* value) {
    objc_setAssociatedObject(object, key, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static NSValue* MosaicQtSizeValue(CGSize size) {
    return [NSValue value:&size withObjCType:@encode(CGSize)];
}

static CGSize MosaicQtSize(id object, const void* key, CGSize fallback) {
    NSValue* value = objc_getAssociatedObject(object, key);
    if (value == nil || strcmp(value.objCType, @encode(CGSize)) != 0) {
        return fallback;
    }
    CGSize size = fallback;
    [value getValue:&size size:sizeof(size)];
    return size;
}

static char MosaicQtStyleMaskKey;
static char MosaicQtCollectionBehaviorKey;
static char MosaicQtLevelKey;
static char MosaicQtHasShadowKey;
static char MosaicQtIgnoresMouseEventsKey;
static char MosaicQtContentMinSizeKey;
static char MosaicQtContentMaxSizeKey;
static char MosaicQtResizeIncrementsKey;
static char MosaicQtAlphaValueKey;
static char MosaicQtTitlebarTransparentKey;
static char MosaicQtRepresentedFilenameKey;
static char MosaicQtStandardButtonsKey;
static char MosaicQtBorderThicknessKey;
static char MosaicQtBorderAutorecalculateKey;
static char MosaicQtFirstResponderKey;
static char MosaicQtWindowNumberKey;
static char MosaicQtDelegateKey;
static char MosaicQtAcceptsMouseMovedEventsKey;
static char MosaicQtHidesOnDeactivateKey;
static char MosaicQtMiniaturizedKey;
static char MosaicQtZoomedKey;
static char MosaicQtSheetParentKey;
static char MosaicQtAttachedSheetKey;
static char MosaicQtChildWindowsKey;
static char MosaicQtParentWindowKey;
static char MosaicQtEnabledKey;
static char MosaicQtButtonImageKey;

@interface NSButton (MosaicQtCocoaButtonContract)
@property(nonatomic, assign, getter=isEnabled) BOOL enabled;
@property(nonatomic, strong) id image;
@end

@implementation NSButton (MosaicQtCocoaButtonContract)
- (BOOL)isEnabled {
    return [MosaicQtNumber(self, &MosaicQtEnabledKey, @YES) boolValue];
}

- (void)setEnabled:(BOOL)enabled {
    MosaicQtSetNumber(self, &MosaicQtEnabledKey, @(enabled));
}

- (id)image {
    return objc_getAssociatedObject(self, &MosaicQtButtonImageKey);
}

- (void)setImage:(id)image {
    objc_setAssociatedObject(self,
                             &MosaicQtButtonImageKey,
                             image,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
@end

@interface NSView (MosaicQtCocoaViewContract)
@property(nonatomic, readonly) NSWindow* window;
@property(nonatomic, readonly) MosaicAppKitEdgeInsets safeAreaInsets;
@property(nonatomic, readonly) BOOL inLiveResize;
@property(nonatomic, readonly) NSView* nextValidKeyView;
@property(nonatomic, readonly) BOOL needsPanelToBecomeKey;
- (void)removeFromSuperview;
- (NSView*)hitTest:(CGPoint)point;
- (CGRect)convertRect:(CGRect)rect toView:(NSView*)view;
- (CGRect)convertRect:(CGRect)rect fromView:(NSView*)view;
@end

@implementation NSView (MosaicQtCocoaViewContract)
- (NSWindow*)window {
    SEL nextSelector = NSSelectorFromString(@"nextResponder");
    id responder = self;
    Class windowClass = NSClassFromString(@"NSWindow");
    for (NSUInteger depth = 0; depth < 16 && responder != nil; ++depth) {
        if (windowClass != Nil && [responder isKindOfClass:windowClass]) {
            return (NSWindow*)responder;
        }
        if (![responder respondsToSelector:nextSelector]) {
            break;
        }
        responder = ((id (*)(id, SEL))objc_msgSend)(responder, nextSelector);
    }
    return nil;
}

- (MosaicAppKitEdgeInsets)safeAreaInsets {
    return (MosaicAppKitEdgeInsets){0, 0, 0, 0};
}

- (BOOL)inLiveResize { return NO; }
- (NSView*)nextValidKeyView { return nil; }
- (BOOL)needsPanelToBecomeKey { return NO; }

- (void)removeFromSuperview {
    SEL superviewSelector = NSSelectorFromString(@"superview");
    SEL subviewsSelector = NSSelectorFromString(@"subviews");
    SEL setSubviewsSelector = NSSelectorFromString(@"setSubviews:");
    if (![self respondsToSelector:superviewSelector]) return;
    id superview = ((id (*)(id, SEL))objc_msgSend)(self, superviewSelector);
    if (superview == nil || ![superview respondsToSelector:subviewsSelector] ||
        ![superview respondsToSelector:setSubviewsSelector]) {
        return;
    }
    NSArray* subviews = ((id (*)(id, SEL))objc_msgSend)(superview, subviewsSelector);
    NSMutableArray* remaining = [subviews mutableCopy] ?: [NSMutableArray array];
    [remaining removeObjectIdenticalTo:self];
    ((void (*)(id, SEL, id))objc_msgSend)(superview, setSubviewsSelector, remaining);
}

- (NSView*)hitTest:(CGPoint)point {
    CGRect bounds = CGRectMake(0, 0, self.frame.size.width, self.frame.size.height);
    return CGRectContainsPoint(bounds, point) ? self : nil;
}

- (CGRect)convertRect:(CGRect)rect toView:(NSView*)view {
    if (view == nil || view == self) return rect;
    CGPoint origin = CGPointMake(rect.origin.x + self.frame.origin.x - view.frame.origin.x,
                                 rect.origin.y + self.frame.origin.y - view.frame.origin.y);
    return (CGRect){origin, rect.size};
}

- (CGRect)convertRect:(CGRect)rect fromView:(NSView*)view {
    if (view == nil || view == self) return rect;
    CGPoint origin = CGPointMake(rect.origin.x + view.frame.origin.x - self.frame.origin.x,
                                 rect.origin.y + view.frame.origin.y - self.frame.origin.y);
    return (CGRect){origin, rect.size};
}
@end

@interface NSScreen (MosaicQtCocoaScreenContract)
@property(nonatomic, readonly) MosaicAppKitEdgeInsets safeAreaInsets;
@end

@implementation NSScreen (MosaicQtCocoaScreenContract)
- (MosaicAppKitEdgeInsets)safeAreaInsets {
    return (MosaicAppKitEdgeInsets){0, 0, 0, 0};
}
@end

@interface NSWindow (MosaicQtCocoaWindowContract)
@property(nonatomic, assign) NSUInteger styleMask;
@property(nonatomic, assign) NSUInteger collectionBehavior;
@property(nonatomic, assign) NSInteger level;
@property(nonatomic, assign) BOOL hasShadow;
@property(nonatomic, assign) BOOL ignoresMouseEvents;
@property(nonatomic, assign) CGSize contentMinSize;
@property(nonatomic, assign) CGSize contentMaxSize;
@property(nonatomic, assign) CGSize resizeIncrements;
@property(nonatomic, assign) CGFloat alphaValue;
@property(nonatomic, assign) BOOL titlebarAppearsTransparent;
@property(nonatomic, copy) NSString* representedFilename;
@property(nonatomic, readonly, getter=isOpaque) BOOL opaque;
@property(nonatomic, readonly, getter=isMiniaturized) BOOL miniaturized;
@property(nonatomic, readonly, getter=isZoomed) BOOL zoomed;
@property(nonatomic, readonly) NSInteger windowNumber;
@property(nonatomic, strong) id firstResponder;
@property(nonatomic, weak) id delegate;
@property(nonatomic, assign) BOOL acceptsMouseMovedEvents;
@property(nonatomic, assign) BOOL hidesOnDeactivate;
@property(nonatomic, readonly) NSScreen* screen;
@property(nonatomic, readonly) CGPoint mouseLocationOutsideOfEventStream;
@property(nonatomic, readonly) NSWindow* sheetParent;
@property(nonatomic, readonly) NSWindow* attachedSheet;
@property(nonatomic, readonly) NSWindow* parentWindow;
@property(nonatomic, readonly, copy) NSArray<NSWindow*>* childWindows;
@property(nonatomic, readonly, getter=isSheet) BOOL sheet;
- (NSButton*)standardWindowButton:(NSInteger)buttonType;
+ (NSButton*)standardWindowButton:(NSInteger)buttonType forStyleMask:(NSUInteger)styleMask;
- (void)setTitleWithRepresentedFilename:(NSString*)filename;
- (void)setContentBorderThickness:(CGFloat)thickness forEdge:(NSUInteger)edge;
- (CGFloat)contentBorderThicknessForEdge:(NSUInteger)edge;
- (void)setAutorecalculatesContentBorderThickness:(BOOL)flag forEdge:(NSUInteger)edge;
- (BOOL)autorecalculatesContentBorderThicknessForEdge:(NSUInteger)edge;
- (BOOL)canBecomeKeyWindow;
- (BOOL)canBecomeMainWindow;
- (BOOL)makeFirstResponder:(id)responder;
- (void)miniaturize:(id)sender;
- (void)deminiaturize:(id)sender;
- (void)zoom:(id)sender;
- (void)toggleFullScreen:(id)sender;
- (void)performWindowDragWithEvent:(id)event;
- (CGRect)convertRectToScreen:(CGRect)rect;
- (CGRect)convertRectFromScreen:(CGRect)rect;
- (void)beginSheet:(NSWindow*)sheet completionHandler:(void (^)(NSInteger result))handler;
- (void)beginCriticalSheet:(NSWindow*)sheet completionHandler:(void (^)(NSInteger result))handler;
- (void)endSheet:(NSWindow*)sheet;
- (void)addChildWindow:(NSWindow*)child ordered:(NSInteger)place;
- (void)removeChildWindow:(NSWindow*)child;
- (void)close;
- (void)performClose:(id)sender;
- (void)sendEvent:(id)event;
@end

@implementation NSWindow (MosaicQtCocoaWindowContract)
- (NSUInteger)styleMask {
    return [MosaicQtNumber(self, &MosaicQtStyleMaskKey, @0) unsignedIntegerValue];
}

- (void)setStyleMask:(NSUInteger)styleMask {
    MosaicQtSetNumber(self, &MosaicQtStyleMaskKey, @(styleMask));
}

- (NSUInteger)collectionBehavior {
    return [MosaicQtNumber(self, &MosaicQtCollectionBehaviorKey, @0) unsignedIntegerValue];
}

- (void)setCollectionBehavior:(NSUInteger)value {
    MosaicQtSetNumber(self, &MosaicQtCollectionBehaviorKey, @(value));
}

- (NSInteger)level {
    return [MosaicQtNumber(self, &MosaicQtLevelKey, @0) integerValue];
}

- (void)setLevel:(NSInteger)value {
    MosaicQtSetNumber(self, &MosaicQtLevelKey, @(value));
}

- (BOOL)hasShadow {
    return [MosaicQtNumber(self, &MosaicQtHasShadowKey, @YES) boolValue];
}

- (void)setHasShadow:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtHasShadowKey, @(value));
}

- (BOOL)ignoresMouseEvents {
    return [MosaicQtNumber(self, &MosaicQtIgnoresMouseEventsKey, @NO) boolValue];
}

- (void)setIgnoresMouseEvents:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtIgnoresMouseEventsKey, @(value));
}

- (CGSize)contentMinSize {
    return MosaicQtSize(self, &MosaicQtContentMinSizeKey, CGSizeZero);
}

- (void)setContentMinSize:(CGSize)value {
    objc_setAssociatedObject(self, &MosaicQtContentMinSizeKey,
                             MosaicQtSizeValue(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (CGSize)contentMaxSize {
    return MosaicQtSize(self, &MosaicQtContentMaxSizeKey,
                        CGSizeMake(CGFLOAT_MAX, CGFLOAT_MAX));
}

- (void)setContentMaxSize:(CGSize)value {
    objc_setAssociatedObject(self, &MosaicQtContentMaxSizeKey,
                             MosaicQtSizeValue(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (CGSize)resizeIncrements {
    return MosaicQtSize(self, &MosaicQtResizeIncrementsKey, CGSizeMake(1, 1));
}

- (void)setResizeIncrements:(CGSize)value {
    objc_setAssociatedObject(self, &MosaicQtResizeIncrementsKey,
                             MosaicQtSizeValue(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (CGFloat)alphaValue {
    return (CGFloat)[MosaicQtNumber(self, &MosaicQtAlphaValueKey, @1.0) doubleValue];
}

- (void)setAlphaValue:(CGFloat)value {
    MosaicQtSetNumber(self, &MosaicQtAlphaValueKey, @(value));
}

- (BOOL)titlebarAppearsTransparent {
    return [MosaicQtNumber(self, &MosaicQtTitlebarTransparentKey, @NO) boolValue];
}

- (void)setTitlebarAppearsTransparent:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtTitlebarTransparentKey, @(value));
}

- (NSString*)representedFilename {
    return objc_getAssociatedObject(self, &MosaicQtRepresentedFilenameKey);
}

- (void)setRepresentedFilename:(NSString*)filename {
    objc_setAssociatedObject(self, &MosaicQtRepresentedFilenameKey,
                             [filename copy], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (void)setTitleWithRepresentedFilename:(NSString*)filename {
    self.representedFilename = filename;
    SEL titleSelector = NSSelectorFromString(@"setTitle:");
    if ([self respondsToSelector:titleSelector]) {
        NSString* title = filename.lastPathComponent ?: @"";
        ((void (*)(id, SEL, id))objc_msgSend)(self, titleSelector, title);
    }
}

- (NSMutableDictionary*)mosaicQtStandardButtons {
    NSMutableDictionary* buttons = objc_getAssociatedObject(self, &MosaicQtStandardButtonsKey);
    if (buttons == nil) {
        buttons = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicQtStandardButtonsKey,
                                 buttons, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return buttons;
}

+ (NSButton*)standardWindowButton:(NSInteger)buttonType forStyleMask:(NSUInteger)styleMask {
    (void)buttonType;
    (void)styleMask;
    Class buttonClass = NSClassFromString(@"NSButton");
    NSButton* button = buttonClass != Nil ? [[buttonClass alloc] init] : nil;
    button.enabled = YES;
    button.frame = CGRectMake(0, 0, 14, 14);
    return button;
}

- (NSButton*)standardWindowButton:(NSInteger)buttonType {
    NSNumber* key = @(buttonType);
    NSButton* button = [self mosaicQtStandardButtons][key];
    if (button == nil) {
        button = [[self class] standardWindowButton:buttonType forStyleMask:self.styleMask];
        if (button != nil) [self mosaicQtStandardButtons][key] = button;
    }
    return button;
}

- (NSMutableDictionary*)mosaicQtBorderDictionaryForKey:(const void*)key {
    NSMutableDictionary* values = objc_getAssociatedObject(self, key);
    if (values == nil) {
        values = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, key, values, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return values;
}

- (void)setContentBorderThickness:(CGFloat)thickness forEdge:(NSUInteger)edge {
    [self mosaicQtBorderDictionaryForKey:&MosaicQtBorderThicknessKey][@(edge)] = @(thickness);
}

- (CGFloat)contentBorderThicknessForEdge:(NSUInteger)edge {
    NSNumber* value = [self mosaicQtBorderDictionaryForKey:&MosaicQtBorderThicknessKey][@(edge)];
    return value != nil ? (CGFloat)value.doubleValue : 0;
}

- (void)setAutorecalculatesContentBorderThickness:(BOOL)flag forEdge:(NSUInteger)edge {
    [self mosaicQtBorderDictionaryForKey:&MosaicQtBorderAutorecalculateKey][@(edge)] = @(flag);
}

- (BOOL)autorecalculatesContentBorderThicknessForEdge:(NSUInteger)edge {
    NSNumber* value = [self mosaicQtBorderDictionaryForKey:&MosaicQtBorderAutorecalculateKey][@(edge)];
    return value != nil ? value.boolValue : YES;
}

- (BOOL)isOpaque { return YES; }
- (id)backgroundColor { return nil; }
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }

- (id)firstResponder {
    return objc_getAssociatedObject(self, &MosaicQtFirstResponderKey);
}

- (void)setFirstResponder:(id)responder {
    objc_setAssociatedObject(self, &MosaicQtFirstResponderKey,
                             responder, OBJC_ASSOCIATION_ASSIGN);
}

- (BOOL)makeFirstResponder:(id)responder {
    self.firstResponder = responder;
    return YES;
}

- (NSInteger)windowNumber {
    NSNumber* number = objc_getAssociatedObject(self, &MosaicQtWindowNumberKey);
    if (number == nil) {
        static NSInteger nextWindowNumber = 1;
        @synchronized([NSWindow class]) {
            number = objc_getAssociatedObject(self, &MosaicQtWindowNumberKey);
            if (number == nil) {
                number = @(nextWindowNumber++);
                objc_setAssociatedObject(self, &MosaicQtWindowNumberKey,
                                         number, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
        }
    }
    return number.integerValue;
}

- (id)delegate { return objc_getAssociatedObject(self, &MosaicQtDelegateKey); }
- (void)setDelegate:(id)delegate {
    objc_setAssociatedObject(self, &MosaicQtDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}

- (BOOL)acceptsMouseMovedEvents {
    return [MosaicQtNumber(self, &MosaicQtAcceptsMouseMovedEventsKey, @NO) boolValue];
}
- (void)setAcceptsMouseMovedEvents:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtAcceptsMouseMovedEventsKey, @(value));
}

- (BOOL)hidesOnDeactivate {
    return [MosaicQtNumber(self, &MosaicQtHidesOnDeactivateKey, @NO) boolValue];
}
- (void)setHidesOnDeactivate:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtHidesOnDeactivateKey, @(value));
}

- (NSScreen*)screen {
    Class screenClass = NSClassFromString(@"NSScreen");
    SEL selector = NSSelectorFromString(@"mainScreen");
    return (screenClass != Nil && [screenClass respondsToSelector:selector])
        ? ((id (*)(id, SEL))objc_msgSend)(screenClass, selector)
        : nil;
}

- (CGPoint)mouseLocationOutsideOfEventStream { return CGPointZero; }
- (CGRect)convertRectToScreen:(CGRect)rect { return rect; }
- (CGRect)convertRectFromScreen:(CGRect)rect { return rect; }
- (void)performWindowDragWithEvent:(id)event { (void)event; }

- (BOOL)isMiniaturized {
    return [MosaicQtNumber(self, &MosaicQtMiniaturizedKey, @NO) boolValue];
}

- (void)miniaturize:(id)sender {
    (void)sender;
    MosaicQtSetNumber(self, &MosaicQtMiniaturizedKey, @YES);
}

- (void)deminiaturize:(id)sender {
    (void)sender;
    MosaicQtSetNumber(self, &MosaicQtMiniaturizedKey, @NO);
    [self makeKeyAndOrderFront:nil];
}

- (BOOL)isZoomed {
    return [MosaicQtNumber(self, &MosaicQtZoomedKey, @NO) boolValue];
}

- (void)zoom:(id)sender {
    (void)sender;
    MosaicQtSetNumber(self, &MosaicQtZoomedKey, @(!self.isZoomed));
}

- (void)toggleFullScreen:(id)sender {
    (void)sender;
    // NSWindowStyleMaskFullScreen is bit 14 on macOS.  Keeping that bit in the
    // emulated style mask is enough for Qt's transition guards; UIKit owns the
    // actual host presentation.
    const NSUInteger fullScreenMask = (NSUInteger)1 << 14;
    const BOOL entering = (self.styleMask & fullScreenMask) == 0;
    self.styleMask = entering ? (self.styleMask | fullScreenMask)
                              : (self.styleMask & ~fullScreenMask);
    NSString* name = entering ? @"NSWindowDidEnterFullScreenNotification"
                              : @"NSWindowDidExitFullScreenNotification";
    [[NSNotificationCenter defaultCenter] postNotificationName:name object:self];
}

- (NSWindow*)sheetParent {
    return objc_getAssociatedObject(self, &MosaicQtSheetParentKey);
}

- (NSWindow*)attachedSheet {
    return objc_getAssociatedObject(self, &MosaicQtAttachedSheetKey);
}

- (BOOL)isSheet { return self.sheetParent != nil; }

- (void)mosaicQtAttachSheet:(NSWindow*)sheet completionHandler:(void (^)(NSInteger))handler {
    if (sheet == nil) return;
    objc_setAssociatedObject(self, &MosaicQtAttachedSheetKey,
                             sheet, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(sheet, &MosaicQtSheetParentKey,
                             self, OBJC_ASSOCIATION_ASSIGN);
    [sheet orderFront:nil];
    (void)handler;
}

- (void)beginSheet:(NSWindow*)sheet completionHandler:(void (^)(NSInteger))handler {
    [self mosaicQtAttachSheet:sheet completionHandler:handler];
}

- (void)beginCriticalSheet:(NSWindow*)sheet completionHandler:(void (^)(NSInteger))handler {
    [self mosaicQtAttachSheet:sheet completionHandler:handler];
}

- (void)endSheet:(NSWindow*)sheet {
    if (sheet == nil || self.attachedSheet != sheet) return;
    [sheet orderOut:nil];
    objc_setAssociatedObject(sheet, &MosaicQtSheetParentKey, nil, OBJC_ASSOCIATION_ASSIGN);
    objc_setAssociatedObject(self, &MosaicQtAttachedSheetKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (NSMutableArray*)mosaicQtMutableChildWindows {
    NSMutableArray* children = objc_getAssociatedObject(self, &MosaicQtChildWindowsKey);
    if (children == nil) {
        children = [NSMutableArray array];
        objc_setAssociatedObject(self, &MosaicQtChildWindowsKey,
                                 children, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return children;
}

- (NSArray<NSWindow*>*)childWindows {
    return [[self mosaicQtMutableChildWindows] copy];
}

- (NSWindow*)parentWindow {
    return objc_getAssociatedObject(self, &MosaicQtParentWindowKey);
}

- (void)addChildWindow:(NSWindow*)child ordered:(NSInteger)place {
    (void)place;
    if (child == nil || [[self mosaicQtMutableChildWindows] containsObject:child]) return;
    [[self mosaicQtMutableChildWindows] addObject:child];
    objc_setAssociatedObject(child, &MosaicQtParentWindowKey, self, OBJC_ASSOCIATION_ASSIGN);
}

- (void)removeChildWindow:(NSWindow*)child {
    if (child == nil) return;
    [[self mosaicQtMutableChildWindows] removeObjectIdenticalTo:child];
    objc_setAssociatedObject(child, &MosaicQtParentWindowKey, nil, OBJC_ASSOCIATION_ASSIGN);
}

- (void)close {
    [self orderOut:nil];
}

- (void)performClose:(id)sender {
    (void)sender;
    [self close];
}

- (void)sendEvent:(id)event {
    (void)event;
    // NSApplication's compatibility surface owns host-to-guest event routing.
}
@end
