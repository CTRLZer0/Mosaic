/*
 * Mosaic — native guest child-view presentation implementation
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presents UIKit-backed child views inside the same guest canvas and
 * WindowServer coordinate/stacking model used by QPA. The bridge owns no
 * top-level geometry, focus or screen model of its own.
 * Changelog:
 * - 2026-09-01: let the surface input overlay pass through only when WindowServer
 *               says a native child view's owner is top-most at the hit point.
 * - 2026-09-01: initial generic WindowServer-owned native child-view bridge.
 */
#import "MosaicGuestConsoleController+NativeViews.h"

#import "MosaicGuestInputView.h"

#include <mosaic/windowserver/WindowServer.h>

#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#include <cmath>

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestWindowRecord;

@interface MosaicGuestWindowServerState : NSObject
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowRecord*>* byGuestKey;
@property(nonatomic, assign) CGSize screenSize;
- (mosaic::windowserver::WindowServer&)server;
@end

@interface MosaicGuestWindowRecord : NSObject
@property(nonatomic, assign) mosaic::windowserver::WindowID serverID;
@property(nonatomic, strong, nullable) UIView* surfaceView;
@end

@interface MosaicGuestConsoleController (MosaicNativeGuestViewsPrivate)
@property(nonatomic, strong) UITextView* consoleView;
@property(nonatomic, strong) UIActivityIndicatorView* activityView;
@property(nonatomic, strong) UIView* guestSurfaceView;
@property(nonatomic, strong) UIView* guestCanvasView;
@property(nonatomic, strong) MosaicGuestInputView* guestImageView;
@property(nonatomic, strong) UIButton* guestCloseButton;
- (MosaicGuestWindowServerState*)mosaic_windowServerState;
- (CGRect)mosaic_qtHostFrameForLogicalFrame:(CGRect)frame screenSize:(CGSize)screenSize;
- (void)mosaic_layoutFromWindowServer;
- (void)presentGuestState:(NSDictionary*)state;
- (BOOL)convertGuestPoint:(CGPoint)point clampOutside:(BOOL)clampOutside
                toLogical:(CGPoint*)logical;
@end

@interface MosaicNativeGuestViewRecord : NSObject
@property(nonatomic, strong, nullable) UIView* view;
@property(nonatomic, assign) uint64_t ownerWindowID;
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) BOOL hasLogicalFrame;
@property(nonatomic, assign) BOOL fillsOwner;
@property(nonatomic, assign) BOOL visible;
@property(nonatomic, assign) uint64_t insertionOrder;
@end
@implementation MosaicNativeGuestViewRecord @end

static char MosaicNativeGuestViewRecordsKey;
static uint64_t MosaicNativeGuestViewNextOrder = 1;

@interface MosaicGuestInputView (MosaicNativeGuestPassthrough)
- (BOOL)mosaic_nativeGuestPointInside:(CGPoint)point
                             withEvent:(nullable UIEvent*)event;
@end

@implementation MosaicGuestInputView (MosaicNativeGuestPassthrough)
- (BOOL)mosaic_nativeGuestPointInside:(CGPoint)point
                             withEvent:(nullable UIEvent*)event {
    MosaicGuestInputPassthroughHandler passthrough = self.passthroughHandler;
    if (passthrough != nil && passthrough(point)) return NO;
    return [self mosaic_nativeGuestPointInside:point withEvent:event];
}
@end

@implementation MosaicGuestConsoleController (MosaicNativeGuestViews)

- (NSMutableDictionary<NSString*, MosaicNativeGuestViewRecord*>*)mosaic_nativeGuestViewRecords {
    NSMutableDictionary* records = objc_getAssociatedObject(self, &MosaicNativeGuestViewRecordsKey);
    if (records != nil) return records;
    records = [NSMutableDictionary dictionary];
    objc_setAssociatedObject(self, &MosaicNativeGuestViewRecordsKey, records,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    __weak __typeof__(self) weakSelf = self;
    self.guestImageView.passthroughHandler = ^BOOL(CGPoint point) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        return strongSelf != nil && [strongSelf mosaic_shouldPassthroughGuestInputAtPoint:point];
    };
    return records;
}

- (MosaicNativeGuestViewRecord*)mosaic_nativeRecordForIdentifier:(NSString*)identifier
                                                          create:(BOOL)create {
    if (identifier.length == 0) return nil;
    NSMutableDictionary* records = [self mosaic_nativeGuestViewRecords];
    MosaicNativeGuestViewRecord* record = records[identifier];
    if (record == nil && create) {
        record = [MosaicNativeGuestViewRecord new];
        record.visible = YES;
        @synchronized ([MosaicNativeGuestViewRecord class]) {
            if (MosaicNativeGuestViewNextOrder == UINT64_MAX) MosaicNativeGuestViewNextOrder = 1;
            record.insertionOrder = MosaicNativeGuestViewNextOrder++;
        }
        records[identifier] = record;
    }
    return record;
}

- (BOOL)mosaic_shouldPassthroughGuestInputAtPoint:(CGPoint)point {
    NSMutableDictionary<NSString*, MosaicNativeGuestViewRecord*>* records =
        [self mosaic_nativeGuestViewRecords];
    if (records.count == 0) return NO;

    CGPoint logical = CGPointZero;
    if (![self convertGuestPoint:point clampOutside:NO toLogical:&logical]) return NO;

    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    const auto hit = state.server.hitTest((double)logical.x, (double)logical.y);
    if (!hit.has_value()) return NO;

    for (MosaicNativeGuestViewRecord* record in records.allValues) {
        UIView* view = record.view;
        if (view == nil || view.hidden || view.superview != self.guestCanvasView ||
            !CGRectContainsPoint(view.frame, point) || record.ownerWindowID == 0) continue;
        MosaicGuestWindowRecord* ownerRecord = state.byGuestKey[@(record.ownerWindowID)];
        if (ownerRecord != nil && ownerRecord.serverID == *hit) return YES;
    }
    return NO;
}

- (void)mosaic_registerNativeGuestView:(UIView*)view identifier:(NSString*)identifier {
    if (view == nil || identifier.length == 0) return;
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf mosaic_registerNativeGuestView:view identifier:identifier];
        });
        return;
    }
    MosaicNativeGuestViewRecord* record = [self mosaic_nativeRecordForIdentifier:identifier create:YES];
    if (record.view != nil && record.view != view) [record.view removeFromSuperview];
    record.view = view;
    [self mosaic_layoutNativeGuestViews];
}

- (void)mosaic_setNativeGuestViewOwnerWindowID:(uint64_t)ownerWindowID
                                     identifier:(NSString*)identifier {
    if (identifier.length == 0) return;
    MosaicNativeGuestViewRecord* record = [self mosaic_nativeRecordForIdentifier:identifier create:YES];
    record.ownerWindowID = ownerWindowID;
    if (NSThread.isMainThread) [self mosaic_layoutNativeGuestViews];
    else dispatch_async(dispatch_get_main_queue(), ^{ [self mosaic_layoutNativeGuestViews]; });
}

- (void)mosaic_setNativeGuestViewLogicalFrame:(CGRect)logicalFrame
                                    identifier:(NSString*)identifier {
    if (identifier.length == 0 || !std::isfinite(logicalFrame.origin.x) ||
        !std::isfinite(logicalFrame.origin.y) || !std::isfinite(logicalFrame.size.width) ||
        !std::isfinite(logicalFrame.size.height) || logicalFrame.size.width < 0.0 ||
        logicalFrame.size.height < 0.0) return;
    MosaicNativeGuestViewRecord* record = [self mosaic_nativeRecordForIdentifier:identifier create:YES];
    record.logicalFrame = logicalFrame;
    record.hasLogicalFrame = YES;
    if (NSThread.isMainThread) [self mosaic_layoutNativeGuestViews];
    else dispatch_async(dispatch_get_main_queue(), ^{ [self mosaic_layoutNativeGuestViews]; });
}

- (void)mosaic_setNativeGuestViewFillsOwner:(BOOL)fillsOwner
                                  identifier:(NSString*)identifier {
    if (identifier.length == 0) return;
    MosaicNativeGuestViewRecord* record = [self mosaic_nativeRecordForIdentifier:identifier create:YES];
    record.fillsOwner = fillsOwner;
    if (NSThread.isMainThread) [self mosaic_layoutNativeGuestViews];
    else dispatch_async(dispatch_get_main_queue(), ^{ [self mosaic_layoutNativeGuestViews]; });
}

- (void)mosaic_setNativeGuestViewVisible:(BOOL)visible identifier:(NSString*)identifier {
    if (identifier.length == 0) return;
    MosaicNativeGuestViewRecord* record = [self mosaic_nativeRecordForIdentifier:identifier create:YES];
    record.visible = visible;
    if (NSThread.isMainThread) [self mosaic_layoutNativeGuestViews];
    else dispatch_async(dispatch_get_main_queue(), ^{ [self mosaic_layoutNativeGuestViews]; });
}

- (void)mosaic_unregisterNativeGuestViewWithIdentifier:(NSString*)identifier {
    if (identifier.length == 0) return;
    void (^remove)(void) = ^{
        NSMutableDictionary* records = [self mosaic_nativeGuestViewRecords];
        MosaicNativeGuestViewRecord* record = records[identifier];
        [record.view removeFromSuperview];
        [records removeObjectForKey:identifier];
        [self mosaic_layoutNativeGuestViews];
    };
    if (NSThread.isMainThread) remove();
    else dispatch_async(dispatch_get_main_queue(), remove);
}

- (void)mosaic_activateNativeGuestPresentation {
    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];
}

- (void)mosaic_layoutNativeGuestViews {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf mosaic_layoutNativeGuestViews]; });
        return;
    }

    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    const CGSize screenSize = state.screenSize;
    if (screenSize.width <= 0.0 || screenSize.height <= 0.0 || self.guestCanvasView == nil) {
        for (MosaicNativeGuestViewRecord* record in [self mosaic_nativeGuestViewRecords].allValues)
            record.view.hidden = YES;
        return;
    }

    BOOL hasPresentedNativeView = NO;
    NSArray<MosaicNativeGuestViewRecord*>* ordered =
        [[[self mosaic_nativeGuestViewRecords] allValues]
            sortedArrayUsingComparator:^NSComparisonResult(MosaicNativeGuestViewRecord* left,
                                                            MosaicNativeGuestViewRecord* right) {
        if (left.insertionOrder < right.insertionOrder) return NSOrderedAscending;
        if (left.insertionOrder > right.insertionOrder) return NSOrderedDescending;
        return NSOrderedSame;
    }];

    for (MosaicNativeGuestViewRecord* record in ordered) {
        UIView* view = record.view;
        if (view == nil || record.ownerWindowID == 0) {
            view.hidden = YES;
            continue;
        }
        MosaicGuestWindowRecord* ownerRecord = state.byGuestKey[@(record.ownerWindowID)];
        if (ownerRecord == nil || ownerRecord.serverID == 0) {
            view.hidden = YES;
            continue;
        }
        const auto owner = state.server.window(ownerRecord.serverID);
        if (!owner.has_value()) {
            view.hidden = YES;
            continue;
        }

        CGRect local = record.fillsOwner
            ? CGRectMake(0.0, 0.0, owner->frame.width, owner->frame.height)
            : record.logicalFrame;
        if (!record.fillsOwner && !record.hasLogicalFrame) {
            view.hidden = YES;
            continue;
        }
        CGRect absolute = CGRectMake(owner->frame.x + local.origin.x,
                                     owner->frame.y + local.origin.y,
                                     local.size.width, local.size.height);
        CGRect hostFrame = [self mosaic_qtHostFrameForLogicalFrame:absolute screenSize:screenSize];
        if (CGRectIsEmpty(hostFrame) || !std::isfinite(hostFrame.origin.x) ||
            !std::isfinite(hostFrame.origin.y)) {
            view.hidden = YES;
            continue;
        }

        if (view.superview != self.guestCanvasView) {
            [view removeFromSuperview];
            [self.guestCanvasView addSubview:view];
        }
        view.frame = hostFrame;
        view.layer.zPosition = (CGFloat)owner->zOrder;
        view.hidden = !record.visible || !owner->visible;
        view.userInteractionEnabled = YES;
        hasPresentedNativeView |= !view.hidden;
    }

    if (hasPresentedNativeView) [self mosaic_activateNativeGuestPresentation];
}

- (void)mosaic_nativeViewsLayoutFromWindowServer {
    [self mosaic_nativeViewsLayoutFromWindowServer];
    [self mosaic_layoutNativeGuestViews];
}

- (void)mosaic_nativeViewsPresentGuestState:(NSDictionary*)state {
    [self mosaic_nativeViewsPresentGuestState:state];
    [self mosaic_layoutNativeGuestViews];
}

@end

static void MosaicNativeViewsExchange(Class cls, SEL original, SEL replacement) {
    Method left = class_getInstanceMethod(cls, original);
    Method right = class_getInstanceMethod(cls, replacement);
    if (left != NULL && right != NULL) method_exchangeImplementations(left, right);
}

__attribute__((constructor))
static void MosaicInstallNativeGuestViewPresentation(void) {
    Class controllerClass = NSClassFromString(@"MosaicGuestConsoleController");
    if (controllerClass != Nil) {
        MosaicNativeViewsExchange(controllerClass, @selector(mosaic_layoutFromWindowServer),
                                  @selector(mosaic_nativeViewsLayoutFromWindowServer));
        MosaicNativeViewsExchange(controllerClass, @selector(presentGuestState:),
                                  @selector(mosaic_nativeViewsPresentGuestState:));
    }

    Class inputClass = NSClassFromString(@"MosaicGuestInputView");
    if (inputClass != Nil) {
        MosaicNativeViewsExchange(inputClass, @selector(pointInside:withEvent:),
                                  @selector(mosaic_nativeGuestPointInside:withEvent:));
    }
}

NS_ASSUME_NONNULL_END
