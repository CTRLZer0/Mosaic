/*
 * Mosaic — Qt/Cocoa palette compatibility contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: type-safe AppKit system colors required by Qt Cocoa bootstrap.
 * Changelog:
 * - 2026-08-29 — harden palette validation for the iPhoneOS Objective-C compiler.
 * - 2026-08-29 — guarantee Qt 6.8 palette selectors return NSColor objects.
 */

#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdio.h>

static id MosaicQtColorMake(id colorClass, CGFloat red, CGFloat green,
                            CGFloat blue, CGFloat alpha) {
    SEL selector = sel_registerName("colorWithCalibratedRed:green:blue:alpha:");
    if (colorClass == Nil || ![colorClass respondsToSelector:selector]) return nil;
    id value = ((id (*)(id, SEL, CGFloat, CGFloat, CGFloat, CGFloat))objc_msgSend)(
        colorClass, selector, red, green, blue, alpha);
    if (getenv("MOSAIC_DIAGNOSTICS") != NULL && value != nil) {
        fprintf(stderr, "[MosaicQtColors] make class=%s value=%s %p\n",
                class_getName(colorClass), class_getName(object_getClass(value)), value);
    }
    return value;
}

static id MosaicQtColorBlack(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 1.0);
}

static id MosaicQtColorWhite(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 1.0, 1.0, 1.0, 1.0);
}

static id MosaicQtColorDisabledText(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.5);
}

static id MosaicQtColorSecondaryText(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.55);
}

static id MosaicQtColorTertiaryText(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.38);
}

static id MosaicQtColorQuaternaryText(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.20);
}

static id MosaicQtColorControl(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.93, 0.93, 0.93, 1.0);
}

static id MosaicQtColorSelected(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.25, 0.50, 0.95, 1.0);
}

static id MosaicQtColorInactiveSelected(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.82, 0.86, 0.94, 1.0);
}

static id MosaicQtColorLink(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.06, 0.32, 0.82, 1.0);
}

static id MosaicQtColorPlaceholder(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.35);
}

static id MosaicQtColorShadow(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicQtColorMake(self, 0.0, 0.0, 0.0, 0.5);
}

static id MosaicQtAlternatingBackgroundColors(id self, SEL _cmd) {
    (void)_cmd;
    id base = MosaicQtColorMake(self, 1.0, 1.0, 1.0, 1.0);
    id alternate = MosaicQtColorMake(self, 0.96, 0.96, 0.96, 1.0);
    if (base == nil || alternate == nil) return @[];
    return @[base, alternate];
}

static id MosaicQtGenericCMYKColorSpace(id self, SEL _cmd) {
    (void)_cmd;
    static id space;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        space = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("alloc"));
        space = ((id (*)(id, SEL))objc_msgSend)(space, sel_registerName("init"));
    });
    return space;
}

static void MosaicQtInstallClassMethod(Class cls, const char* selectorName,
                                       IMP implementation, const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    Class meta = object_getClass(cls);
    class_replaceMethod(meta, selector, implementation, types);
}

static BOOL MosaicQtPaletteColorContractIsValid(Class colorClass, const char* selectorName) {
    if (colorClass == Nil) return NO;
    SEL selector = sel_registerName(selectorName);
    if (![colorClass respondsToSelector:selector]) return NO;
    id value = ((id (*)(id, SEL))objc_msgSend)(colorClass, selector);
    return value != nil && [value isKindOfClass:colorClass];
}

static void MosaicQtValidatePaletteColorContracts(Class colorClass) {
    static const char* const selectors[] = {
        "windowBackgroundColor", "textBackgroundColor", "selectedControlColor",
        "unemphasizedSelectedContentBackgroundColor", "shadowColor",
        "controlTextColor", "disabledControlTextColor", "controlColor",
        "linkColor", "placeholderTextColor", "controlAccentColor",
        "headerTextColor", "textColor", "labelColor",
        "selectedMenuItemTextColor", "selectedContentBackgroundColor",
        "unemphasizedSelectedTextColor", "alternateSelectedControlTextColor",
    };
    for (NSUInteger index = 0; index < sizeof(selectors) / sizeof(selectors[0]); ++index) {
        if (MosaicQtPaletteColorContractIsValid(colorClass, selectors[index])) continue;
        fprintf(stderr, "[MosaicAppKit] invalid Qt palette color contract: +[%s %s]\n",
                class_getName(colorClass), selectors[index]);
    }

    SEL alternatingSelector = sel_registerName("alternatingContentBackgroundColors");
    id alternatingValue = [colorClass respondsToSelector:alternatingSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(colorClass, alternatingSelector) : nil;
    NSArray* alternatingColors = [alternatingValue isKindOfClass:[NSArray class]]
        ? (NSArray*)alternatingValue : nil;
    BOOL validAlternating = alternatingColors.count >= 2 &&
                            [[alternatingColors objectAtIndex:0] isKindOfClass:colorClass] &&
                            [[alternatingColors objectAtIndex:1] isKindOfClass:colorClass];
    if (!validAlternating) {
        fprintf(stderr, "[MosaicAppKit] invalid Qt alternating background color contract\n");
    }
    fflush(stderr);
}

@interface MOSAICQtPaletteCompatibilityInstaller : NSObject
@end

@implementation MOSAICQtPaletteCompatibilityInstaller
+ (void)load {
    Class colorClass = NSClassFromString(@"NSColor");
    fprintf(stderr, "[MosaicQtColors] installer load NSColor=%p\n", colorClass);
    fflush(stderr);
    if (colorClass == Nil) return;

    /*
     * Qt 6.8.3 stores the results of these class properties in a static
     * QMacPaletteMap as NSColor*. Make that ABI contract explicit so an
     * unrelated mutable collection can never reach qt_mac_toQColor().
     */
    MosaicQtInstallClassMethod(colorClass, "windowBackgroundColor", (IMP)MosaicQtColorWhite, "@@:");
    MosaicQtInstallClassMethod(colorClass, "textBackgroundColor", (IMP)MosaicQtColorWhite, "@@:");
    MosaicQtInstallClassMethod(colorClass, "selectedControlColor", (IMP)MosaicQtColorSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "unemphasizedSelectedContentBackgroundColor", (IMP)MosaicQtColorInactiveSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "shadowColor", (IMP)MosaicQtColorShadow, "@@:");
    MosaicQtInstallClassMethod(colorClass, "controlTextColor", (IMP)MosaicQtColorBlack, "@@:");
    MosaicQtInstallClassMethod(colorClass, "disabledControlTextColor", (IMP)MosaicQtColorDisabledText, "@@:");
    MosaicQtInstallClassMethod(colorClass, "controlColor", (IMP)MosaicQtColorControl, "@@:");
    MosaicQtInstallClassMethod(colorClass, "controlBackgroundColor", (IMP)MosaicQtColorControl, "@@:");
    MosaicQtInstallClassMethod(colorClass, "linkColor", (IMP)MosaicQtColorLink, "@@:");
    MosaicQtInstallClassMethod(colorClass, "placeholderTextColor", (IMP)MosaicQtColorPlaceholder, "@@:");
    MosaicQtInstallClassMethod(colorClass, "controlAccentColor", (IMP)MosaicQtColorSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "headerTextColor", (IMP)MosaicQtColorBlack, "@@:");
    MosaicQtInstallClassMethod(colorClass, "textColor", (IMP)MosaicQtColorBlack, "@@:");
    MosaicQtInstallClassMethod(colorClass, "labelColor", (IMP)MosaicQtColorBlack, "@@:");
    MosaicQtInstallClassMethod(colorClass, "secondaryLabelColor", (IMP)MosaicQtColorSecondaryText, "@@:");
    MosaicQtInstallClassMethod(colorClass, "tertiaryLabelColor", (IMP)MosaicQtColorTertiaryText, "@@:");
    MosaicQtInstallClassMethod(colorClass, "quaternaryLabelColor", (IMP)MosaicQtColorQuaternaryText, "@@:");
    MosaicQtInstallClassMethod(colorClass, "selectedMenuItemTextColor", (IMP)MosaicQtColorWhite, "@@:");
    MosaicQtInstallClassMethod(colorClass, "selectedContentBackgroundColor", (IMP)MosaicQtColorSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "unemphasizedSelectedTextColor", (IMP)MosaicQtColorBlack, "@@:");
    MosaicQtInstallClassMethod(colorClass, "alternateSelectedControlTextColor", (IMP)MosaicQtColorWhite, "@@:");
    MosaicQtInstallClassMethod(colorClass, "selectedTextColor", (IMP)MosaicQtColorWhite, "@@:");
    MosaicQtInstallClassMethod(colorClass, "selectedTextBackgroundColor", (IMP)MosaicQtColorSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "unemphasizedSelectedTextBackgroundColor", (IMP)MosaicQtColorInactiveSelected, "@@:");
    MosaicQtInstallClassMethod(colorClass, "alternatingContentBackgroundColors", (IMP)MosaicQtAlternatingBackgroundColors, "@@:");

    Class colorSpaceClass = NSClassFromString(@"NSColorSpace");
    if (colorSpaceClass != Nil &&
        ![colorSpaceClass respondsToSelector:sel_registerName("genericCMYKColorSpace")]) {
        MosaicQtInstallClassMethod(colorSpaceClass, "genericCMYKColorSpace",
                                  (IMP)MosaicQtGenericCMYKColorSpace, "@@:");
    }

    MosaicQtValidatePaletteColorContracts(colorClass);
    if (getenv("MOSAIC_DIAGNOSTICS") != NULL) {
        const char* selectors[] = {"windowBackgroundColor", "controlTextColor",
                                   "alternatingContentBackgroundColors"};
        for (NSUInteger index = 0; index < sizeof(selectors) / sizeof(selectors[0]); ++index) {
            SEL selector = sel_registerName(selectors[index]);
            id value = ((id (*)(id, SEL))objc_msgSend)(colorClass, selector);
            fprintf(stderr, "[MosaicQtColors] contract +[%s %s] -> %s %p\n",
                    class_getName(colorClass), selectors[index],
                    value != nil ? class_getName(object_getClass(value)) : "<nil>", value);
        }
        fflush(stderr);
    }
}
@end
