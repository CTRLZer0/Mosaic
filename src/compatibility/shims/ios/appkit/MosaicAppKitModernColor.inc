/*
 * Mosaic — modern AppKit color compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: modern NSColor factory selectors shared by desktop frameworks. The
 *         existing Mosaic NSColor representation remains the single color
 *         implementation; this file only exposes newer AppKit construction ABI.
 *
 * Changelog:
 * - 2026-08-31: add +colorWithSRGBRed:green:blue:alpha:.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

static id MosaicAppKitColorWithSRGB(id self, SEL _cmd,
                                    CGFloat red, CGFloat green,
                                    CGFloat blue, CGFloat alpha) {
    (void)_cmd;
    SEL calibrated = sel_registerName("colorWithCalibratedRed:green:blue:alpha:");
    if (![self respondsToSelector:calibrated]) return nil;
    return ((id (*)(id, SEL, CGFloat, CGFloat, CGFloat, CGFloat))objc_msgSend)(
        self, calibrated, red, green, blue, alpha);
}

@interface MOSAICModernColorCompatibilityInstaller : NSObject
@end

@implementation MOSAICModernColorCompatibilityInstaller
+ (void)load {
    Class colorClass = NSClassFromString(@"NSColor");
    if (colorClass == Nil) return;
    Class meta = object_getClass(colorClass);
    SEL selector = sel_registerName("colorWithSRGBRed:green:blue:alpha:");
    if (class_getClassMethod(colorClass, selector) != NULL) return;

    // Object return, self/_cmd, then four CGFloat arguments. CGFloat is double
    // on the arm64 iOS ABI used by Mosaic runners.
    class_addMethod(meta, selector, (IMP)MosaicAppKitColorWithSRGB, "@@:dddd");
}
@end
