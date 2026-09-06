/*
 * Mosaic — guest UIKit input adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: UIKit touch/keyboard sampling and scheduling for guest input.
 * Changelog:
 * - 2026-08-31: preserve transparent overlay hit-testing for WindowServer/Metal surfaces.
 * - 2026-08-31: extract adapter from MosaicGuestConsoleController.
 */
#import "MosaicGuestInputView.h"

#include <mosaic/runtime/TouchInputEngine.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

NS_ASSUME_NONNULL_BEGIN

static NSUInteger MosaicMacKeyCodeForHIDUsage(NSUInteger usage);
static NSUInteger MosaicNSEventModifiers(UIKeyModifierFlags flags);

static CGPoint MosaicPreciseTouchPoint(UITouch* touch, UIView* view) {
    if (touch == nil || view == nil) return CGPointZero;
    if ([touch respondsToSelector:@selector(preciseLocationInView:)]) {
        return [touch preciseLocationInView:view];
    }
    return [touch locationInView:view];
}

static mosaic::runtime::TouchTool MosaicTouchToolForTouch(UITouch* touch) {
    if (touch == nil) return mosaic::runtime::TouchTool::Unknown;
    if (@available(iOS 9.1, *)) {
        if (touch.type == UITouchTypePencil) return mosaic::runtime::TouchTool::Stylus;
    }
    if (@available(iOS 13.4, *)) {
        if (touch.type == UITouchTypeIndirectPointer) {
            return mosaic::runtime::TouchTool::IndirectPointer;
        }
    }
    return mosaic::runtime::TouchTool::Finger;
}

static mosaic::runtime::TouchSample MosaicTouchSampleForTouch(
    UITouch* touch,
    mosaic::runtime::TouchPhase phase,
    UIView* view) {
    mosaic::runtime::TouchSample sample{};
    if (touch == nil || view == nil) return sample;
    sample.id = (uint64_t)(uintptr_t)(__bridge void*)touch;
    sample.phase = phase;
    sample.tool = MosaicTouchToolForTouch(touch);
    const CGPoint point = MosaicPreciseTouchPoint(touch, view);
    sample.point = {(double)point.x, (double)point.y};
    sample.timestamp = touch.timestamp;
    if (touch.maximumPossibleForce > 0.0) {
        sample.pressure = std::clamp(
            (double)(touch.force / touch.maximumPossibleForce), 0.0, 1.0);
    }
    sample.majorRadius = MAX(0.0, touch.majorRadius);
    return sample;
}

// All UIKit sampling, scheduler and hardware-keyboard adaptation lives in this
// translation unit. Presentation controllers consume only the typed callback
// surface declared in MosaicGuestInputView.h.
@implementation MosaicGuestInputView {
    mosaic::runtime::TouchInputEngine _touchEngine;
    NSUInteger _touchCommitGeneration;
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        // Input is an overlay above Metal/WindowServer surfaces, never a visual
        // backing layer. UIImageView/CALayer default opacity would hide them.
        self.opaque = NO;
        self.layer.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        self.multipleTouchEnabled = YES;
        self.userInteractionEnabled = YES;
        if (@available(iOS 13.0, *)) {
            UIHoverGestureRecognizer* hover = [[UIHoverGestureRecognizer alloc]
                initWithTarget:self action:@selector(mosaic_hover:)];
            [self addGestureRecognizer:hover];
        }
    }
    return self;
}

- (void)mosaic_hover:(UIHoverGestureRecognizer*)gesture {
    if (self.mouseHandler == nil || _touchEngine.activeContactCount() != 0) return;
    self.mouseHandler(MOSAICGuestInputKindMouseMove,
                      [gesture locationInView:self], 0, 0);
}

- (void)mosaic_dispatchTouchResult:(
    const mosaic::runtime::TouchInputEngine::Result&)result {
    for (size_t index = 0; index < result.count; ++index) {
        const mosaic::runtime::TouchAction& action = result[index];
        const CGPoint point = CGPointMake((CGFloat)action.point.x,
                                          (CGFloat)action.point.y);
        switch (action.kind) {
            case mosaic::runtime::TouchActionKind::PointerDown:
                if (self.mouseHandler != nil) {
                    self.mouseHandler(MOSAICGuestInputKindMouseDown, point,
                                      action.buttons, action.button);
                }
                break;
            case mosaic::runtime::TouchActionKind::PointerMove:
                if (self.mouseHandler != nil) {
                    self.mouseHandler(MOSAICGuestInputKindMouseMove, point,
                                      action.buttons, action.button);
                }
                break;
            case mosaic::runtime::TouchActionKind::PointerUp:
                if (self.mouseHandler != nil) {
                    self.mouseHandler(MOSAICGuestInputKindMouseUp, point,
                                      action.buttons, action.button);
                }
                break;
            case mosaic::runtime::TouchActionKind::Scroll:
                if (self.scrollHandler != nil) {
                    self.scrollHandler(point, (CGFloat)action.delta.x,
                                       (CGFloat)action.delta.y);
                }
                break;
            case mosaic::runtime::TouchActionKind::None:
                break;
        }
    }
}

- (void)mosaic_processTouches:(NSSet<UITouch*>*)touches
                         phase:(mosaic::runtime::TouchPhase)phase {
    if (touches.count == 0) return;
    std::array<mosaic::runtime::TouchSample,
               mosaic::runtime::TouchInputEngine::kStorageContacts> samples{};
    size_t count = 0;
    for (UITouch* touch in touches) {
        if (count >= samples.size()) break;
        samples[count++] = MosaicTouchSampleForTouch(touch, phase, self);
    }
    [self mosaic_dispatchTouchResult:
        _touchEngine.processFrame(samples.data(), count)];
}

- (void)mosaic_scheduleTouchCommitIfNeeded {
    const NSUInteger generation = ++_touchCommitGeneration;
    const double deadline = _touchEngine.nextCommitDeadline();
    if (!(deadline > 0.0) || !std::isfinite(deadline)) return;

    const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
    const NSTimeInterval delay = MAX(0.0, deadline - now);
    __weak __typeof__(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(delay * (NSTimeInterval)NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil ||
            generation != strongSelf->_touchCommitGeneration) return;
        const double current = NSProcessInfo.processInfo.systemUptime;
        [strongSelf mosaic_dispatchTouchResult:
            strongSelf->_touchEngine.advanceTime(current)];
    });
}

- (BOOL)canBecomeFirstResponder { return YES; }

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent* _Nullable)event {
    (void)event;
    return CGRectContainsPoint(self.bounds, point);
}

- (UIView* _Nullable)inputView {
    // Keep the view first responder so a hardware keyboard/trackpad can feed
    // pressesBegan: and insertText:, but never summon the software keyboard
    // over a guest window on touch.
    return [[UIView alloc] initWithFrame:CGRectZero];
}

- (UIView* _Nullable)inputAccessoryView { return nil; }
- (BOOL)hasText { return NO; }

- (void)insertText:(NSString*)text {
    if (text.length == 0 || self.keyHandler == nil) return;
    self.keyHandler(MOSAICGuestInputKindKeyDown, 0, text, 0, NO);
    self.keyHandler(MOSAICGuestInputKindKeyUp, 0, text, 0, NO);
}

- (void)deleteBackward {
    if (self.keyHandler != nil) {
        self.keyHandler(MOSAICGuestInputKindKeyDown, 51, @"", 0, NO);
        self.keyHandler(MOSAICGuestInputKindKeyUp, 51, @"", 0, NO);
    }
}

- (void)pressesBegan:(NSSet<UIPress*>*)presses
           withEvent:(UIPressesEvent* _Nullable)event {
    (void)event;
    for (UIPress* press in presses) {
        UIKey* key = press.key;
        if (key == nil || self.keyHandler == nil) continue;
        NSUInteger usage = (NSUInteger)key.keyCode;
        self.keyHandler(MOSAICGuestInputKindKeyDown,
                        MosaicMacKeyCodeForHIDUsage(usage),
                        key.characters ?: @"",
                        MosaicNSEventModifiers(key.modifierFlags), NO);
    }
}

- (void)pressesEnded:(NSSet<UIPress*>*)presses
           withEvent:(UIPressesEvent* _Nullable)event {
    (void)event;
    for (UIPress* press in presses) {
        UIKey* key = press.key;
        if (key == nil || self.keyHandler == nil) continue;
        NSUInteger usage = (NSUInteger)key.keyCode;
        self.keyHandler(MOSAICGuestInputKindKeyUp,
                        MosaicMacKeyCodeForHIDUsage(usage),
                        key.characters ?: @"",
                        MosaicNSEventModifiers(key.modifierFlags), NO);
    }
}

- (void)pressesCancelled:(NSSet<UIPress*>*)presses
               withEvent:(UIPressesEvent* _Nullable)event {
    [self pressesEnded:presses withEvent:event];
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches
           withEvent:(UIEvent* _Nullable)event {
    (void)event;
    [self mosaic_processTouches:touches
                           phase:mosaic::runtime::TouchPhase::Began];
    [self mosaic_scheduleTouchCommitIfNeeded];
    [self becomeFirstResponder];
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches
           withEvent:(UIEvent* _Nullable)event {
    // Preserve UIKit's precise coalesced hardware samples for the single-touch
    // path. Multi-touch is processed as one frame so centroid deltas are based
    // on a coherent contact set rather than recognizer-specific translations.
    if (_touchEngine.activeContactCount() <= 1 && touches.count == 1) {
        UITouch* touch = touches.anyObject;
        NSArray<UITouch*>* coalesced =
            event != nil ? [event coalescedTouchesForTouch:touch] : nil;
        if (coalesced.count == 0) coalesced = @[ touch ];
        const NSUInteger start =
            coalesced.count > 8 ? coalesced.count - 8 : 0;
        for (NSUInteger index = start; index < coalesced.count; ++index) {
            mosaic::runtime::TouchSample sample = MosaicTouchSampleForTouch(
                coalesced[index], mosaic::runtime::TouchPhase::Moved, self);
            [self mosaic_dispatchTouchResult:
                _touchEngine.processFrame(&sample, 1)];
        }
        return;
    }
    [self mosaic_processTouches:touches
                           phase:mosaic::runtime::TouchPhase::Moved];
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches
           withEvent:(UIEvent* _Nullable)event {
    (void)event;
    [self mosaic_processTouches:touches
                           phase:mosaic::runtime::TouchPhase::Ended];
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches
               withEvent:(UIEvent* _Nullable)event {
    (void)event;
    [self mosaic_processTouches:touches
                           phase:mosaic::runtime::TouchPhase::Cancelled];
}

@end

static NSUInteger MosaicMacKeyCodeForHIDUsage(NSUInteger usage) {
    static const uint8_t alpha[] = {
        0, 11, 8, 2, 14, 3, 5, 4, 34, 38, 40, 37, 46,
        45, 31, 35, 12, 15, 1, 17, 32, 9, 13, 7, 16, 6,
    };
    if (usage >= 0x04 && usage <= 0x1D) return alpha[usage - 0x04];
    switch (usage) {
        case 0x1E: return 18; case 0x1F: return 19; case 0x20: return 20;
        case 0x21: return 21; case 0x22: return 23; case 0x23: return 22;
        case 0x24: return 26; case 0x25: return 28; case 0x26: return 25;
        case 0x27: return 29; case 0x28: return 36; case 0x29: return 53;
        case 0x2A: return 51; case 0x2B: return 48; case 0x2C: return 49;
        case 0x2D: return 27; case 0x2E: return 24; case 0x2F: return 33;
        case 0x30: return 30; case 0x31: return 42; case 0x33: return 41;
        case 0x34: return 39; case 0x35: return 50; case 0x36: return 43;
        case 0x37: return 47; case 0x38: return 44;
        case 0x3A: return 122; case 0x3B: return 120; case 0x3C: return 99;
        case 0x3D: return 118; case 0x3E: return 96; case 0x3F: return 97;
        case 0x40: return 98; case 0x41: return 100; case 0x42: return 101;
        case 0x43: return 109; case 0x44: return 103; case 0x45: return 111;
        case 0x4A: return 115;
        case 0x4D: return 121; case 0x4E: return 119; case 0x4F: return 124;
        case 0x50: return 123; case 0x51: return 125; case 0x52: return 126;
        case 0x53: return 71; case 0x54: return 75; case 0x55: return 67;
        case 0x56: return 78; case 0x57: return 69; case 0x58: return 76;
        case 0xE0: return 59; case 0xE1: return 56; case 0xE2: return 58;
        case 0xE3: return 55; case 0xE4: return 62; case 0xE5: return 60;
        case 0xE6: return 61; case 0xE7: return 54;
        default: return usage;
    }
}

static NSUInteger MosaicNSEventModifiers(UIKeyModifierFlags flags) {
    NSUInteger result = 0;
    if ((flags & UIKeyModifierAlphaShift) != 0) result |= (1UL << 16);
    if ((flags & UIKeyModifierShift) != 0) result |= (1UL << 17);
    if ((flags & UIKeyModifierControl) != 0) result |= (1UL << 18);
    if ((flags & UIKeyModifierAlternate) != 0) result |= (1UL << 19);
    if ((flags & UIKeyModifierCommand) != 0) result |= (1UL << 20);
    if ((flags & UIKeyModifierNumericPad) != 0) result |= (1UL << 21);
    return result;
}

NS_ASSUME_NONNULL_END
