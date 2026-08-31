/*
 * Mosaic — guest remote input and presentation bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: normalized external-controller input and low-frequency visual
 * snapshots routed through existing guest presentation/transport primitives.
 * Changelog:
 * - 2026-08-29: route remote pointer/scroll/key input through fixed-layout typed records.
 * - 2026-08-29: map normalized remote input directly into guest logical space.
 * - 2026-08-29: capture Metal guests directly from their attached IOSurface.
 * - 2026-08-29: initial external-display remote input bridge.
 */
#import "MosaicGuestConsoleController.h"

#import <QuartzCore/QuartzCore.h>

#import "MosaicInputTransport.h"
#import "MosaicMetalSurfaceView.h"

#include <mosaic/runtime/InputGeometry.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (MosaicRemoteInputPrivate)
- (MosaicMetalSurfaceView*)guestMetalView;
- (CGSize)guestLogicalSize;
- (NSString*)guestInputKey;
- (void)sendGuestKeyEvent:(MOSAICGuestInputKind)kind keyCode:(NSUInteger)keyCode
               characters:(NSString*)characters modifiers:(NSUInteger)modifiers
                 isRepeat:(BOOL)isRepeat;
@end

static MOSAICGuestInputKind MOSAICRemoteInputKindFromPhase(NSString* phase) {
    if ([phase isEqualToString:@"mouseMove"]) return MOSAICGuestInputKindMouseMove;
    if ([phase isEqualToString:@"mouseDown"]) return MOSAICGuestInputKindMouseDown;
    if ([phase isEqualToString:@"mouseUp"]) return MOSAICGuestInputKindMouseUp;
    if ([phase isEqualToString:@"keyDown"]) return MOSAICGuestInputKindKeyDown;
    if ([phase isEqualToString:@"keyUp"]) return MOSAICGuestInputKindKeyUp;
    if ([phase isEqualToString:@"flagsChanged"]) return MOSAICGuestInputKindFlagsChanged;
    return MOSAICGuestInputKindInvalid;
}

@implementation MosaicGuestConsoleController (RemoteInput)

static BOOL MOSAICMapRemotePoint(CGPoint normalizedPoint, CGSize logicalSize, CGPoint* output) {
    if (output == NULL) return NO;
    mosaic::runtime::InputPoint logical{};
    if (!mosaic::runtime::mapNormalizedPointToGuest(
            {(double)normalizedPoint.x, (double)normalizedPoint.y},
            {(double)logicalSize.width, (double)logicalSize.height}, logical)) return NO;
    output->x = (CGFloat)logical.x;
    output->y = (CGFloat)logical.y;
    return YES;
}

- (nullable UIImage*)snapshotGuestPresentation {
    UIImage* surfaceImage = [[self guestMetalView] snapshotCurrentSurface];
    if (surfaceImage != nil) return surfaceImage;
    if (!self.isViewLoaded || CGRectIsEmpty(self.view.bounds)) return nil;

    CGSize source = self.view.bounds.size;
    CGFloat factor = MIN(1.0, 720.0 / MAX(source.width, 1.0));
    CGSize target = CGSizeMake(MAX(1.0, floor(source.width * factor)),
                               MAX(1.0, floor(source.height * factor)));
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = 1.0;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:target format:format];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        CGContextSaveGState(context.CGContext);
        CGContextScaleCTM(context.CGContext, factor, factor);
        [self.view.layer renderInContext:context.CGContext];
        CGContextRestoreGState(context.CGContext);
    }];
}

- (void)sendRemotePointerPhase:(NSString*)phase
                normalizedPoint:(CGPoint)normalizedPoint
                         buttons:(NSUInteger)buttons
                          button:(NSInteger)button {
    NSString* inputKey = [self guestInputKey];
    MOSAICGuestInputKind kind = MOSAICRemoteInputKindFromPhase(phase);
    if (inputKey.length == 0 ||
        (kind != MOSAICGuestInputKindMouseMove &&
         kind != MOSAICGuestInputKindMouseDown &&
         kind != MOSAICGuestInputKindMouseUp)) return;

    CGPoint logical = CGPointZero;
    if (!MOSAICMapRemotePoint(normalizedPoint, [self guestLogicalSize], &logical)) return;
    MOSAICGuestInputEvent event = {};
    event.kind = kind;
    event.x = logical.x;
    event.y = logical.y;
    event.buttons = (uint32_t)buttons;
    event.button = (int32_t)button;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, nil);
}

- (void)sendRemoteScrollAtNormalizedPoint:(CGPoint)normalizedPoint
                                   deltaX:(CGFloat)deltaX
                                   deltaY:(CGFloat)deltaY {
    NSString* inputKey = [self guestInputKey];
    if (inputKey.length == 0) return;
    CGPoint logical = CGPointZero;
    if (!MOSAICMapRemotePoint(normalizedPoint, [self guestLogicalSize], &logical)) return;
    MOSAICGuestInputEvent event = {};
    event.kind = MOSAICGuestInputKindScroll;
    event.x = logical.x;
    event.y = logical.y;
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, nil);
}

- (void)sendRemoteKeyPhase:(NSString*)phase
                   keyCode:(NSUInteger)keyCode
                characters:(NSString*)characters
                 modifiers:(NSUInteger)modifiers
                  isRepeat:(BOOL)isRepeat {
    MOSAICGuestInputKind kind = MOSAICRemoteInputKindFromPhase(phase);
    if (kind != MOSAICGuestInputKindKeyDown &&
        kind != MOSAICGuestInputKindKeyUp &&
        kind != MOSAICGuestInputKindFlagsChanged) return;
    [self sendGuestKeyEvent:kind
                    keyCode:keyCode
                 characters:characters ?: @""
                  modifiers:modifiers
                   isRepeat:isRepeat];
}

@end

NS_ASSUME_NONNULL_END
