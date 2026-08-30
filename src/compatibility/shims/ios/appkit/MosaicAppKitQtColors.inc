/*
 * Mosaic — Qt/Cocoa palette compatibility contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: type-safe, process-lifetime AppKit system colors required by Qt Cocoa bootstrap.
 * Changelog:
 * - 2026-08-30 — preflight critical Qt Cocoa bootstrap selectors and scalar ABIs.
 * - 2026-08-30 — retain system colors for Qt's static raw NSColor pointer table.
 * - 2026-08-29 — harden palette validation for the iPhoneOS Objective-C compiler.
 * - 2026-08-29 — guarantee Qt 6.8 palette selectors return NSColor objects.
 */

#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Qt 6.8's qcocoatheme.mm initializes a process-lifetime C++ table containing
// raw NSColor* values (controlTextColor/textColor/headerTextColor/etc.). On
// macOS those system colors are effectively long-lived objects. Returning a
// fresh autoreleased compatibility color here leaves Qt with a dangling raw
// pointer after the surrounding autorelease pool drains; that address can then
// be reused by an unrelated NSMutableArray and crash later in qt_mac_toQColor.
// Keep every selector-installed system color strongly referenced for the life
// of the process to match AppKit's practical lifetime contract.
static NSMutableDictionary<NSString*, id>* MosaicQtRetainedSystemColors(void) {
    static NSMutableDictionary<NSString*, id>* colors;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        colors = [[NSMutableDictionary alloc] init];
    });
    return colors;
}

static NSString* MosaicQtColorCacheKey(id colorClass, SEL selector) {
    return [NSString stringWithFormat:@"%s:%s",
            colorClass != Nil ? class_getName(colorClass) : "<nil>",
            selector != NULL ? sel_getName(selector) : "<none>"];
}

static id MosaicQtColorMake(id colorClass, SEL selector,
                            CGFloat red, CGFloat green,
                            CGFloat blue, CGFloat alpha) {
    if (colorClass == Nil || selector == NULL) return nil;
    NSString* key = MosaicQtColorCacheKey(colorClass, selector);
    NSMutableDictionary<NSString*, id>* retained = MosaicQtRetainedSystemColors();
    @synchronized (retained) {
        id existing = retained[key];
        if (existing != nil) return existing;

        SEL factory = sel_registerName("colorWithCalibratedRed:green:blue:alpha:");
        if (![colorClass respondsToSelector:factory]) return nil;
        id value = ((id (*)(id, SEL, CGFloat, CGFloat, CGFloat, CGFloat))objc_msgSend)(
            colorClass, factory, red, green, blue, alpha);
        if (value == nil || ![value isKindOfClass:colorClass]) {
            fprintf(stderr,
                    "[MosaicQtColors] rejected system color +[%s %s]: got %s %p\n",
                    class_getName(colorClass), sel_getName(selector),
                    value != nil ? class_getName(object_getClass(value)) : "<nil>", value);
            fflush(stderr);
            return nil;
        }
        retained[key] = value; // strong process-lifetime ownership
        if (getenv("MOSAIC_DIAGNOSTICS") != NULL) {
            fprintf(stderr, "[MosaicQtColors] retain +[%s %s] -> %s %p\n",
                    class_getName(colorClass), sel_getName(selector),
                    class_getName(object_getClass(value)), value);
            fflush(stderr);
        }
        return value;
    }
}

static id MosaicQtColorBlack(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 1.0);
}

static id MosaicQtColorWhite(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 1.0, 1.0, 1.0, 1.0);
}

static id MosaicQtColorDisabledText(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.5);
}

static id MosaicQtColorSecondaryText(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.55);
}

static id MosaicQtColorTertiaryText(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.38);
}

static id MosaicQtColorQuaternaryText(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.20);
}

static id MosaicQtColorControl(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.93, 0.93, 0.93, 1.0);
}

static id MosaicQtColorSelected(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.25, 0.50, 0.95, 1.0);
}

static id MosaicQtColorInactiveSelected(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.82, 0.86, 0.94, 1.0);
}

static id MosaicQtColorLink(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.06, 0.32, 0.82, 1.0);
}

static id MosaicQtColorPlaceholder(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.35);
}

static id MosaicQtColorShadow(id self, SEL _cmd) {
    return MosaicQtColorMake(self, _cmd, 0.0, 0.0, 0.0, 0.5);
}

static id MosaicQtAlternatingBackgroundColors(id self, SEL _cmd) {
    (void)_cmd;
    static NSArray* colors;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        SEL baseKey = sel_registerName("mosaicAlternatingBaseColor");
        SEL alternateKey = sel_registerName("mosaicAlternatingSecondaryColor");
        id base = MosaicQtColorMake(self, baseKey, 1.0, 1.0, 1.0, 1.0);
        id alternate = MosaicQtColorMake(self, alternateKey, 0.96, 0.96, 0.96, 1.0);
        colors = (base != nil && alternate != nil) ? @[base, alternate] : @[];
    });
    return colors;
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
    id first = ((id (*)(id, SEL))objc_msgSend)(colorClass, selector);
    id second = ((id (*)(id, SEL))objc_msgSend)(colorClass, selector);
    // In addition to type safety, require identity stability. This directly
    // protects Qt's static QMacPaletteMap raw pointers from autorelease reuse.
    return first != nil && first == second && [first isKindOfClass:colorClass];
}

static void MosaicQtValidatePaletteColorContracts(Class colorClass) {
    static const char* const selectors[] = {
        // qt_mac_createSystemPalette()
        "windowBackgroundColor", "textBackgroundColor", "selectedControlColor",
        "unemphasizedSelectedContentBackgroundColor", "shadowColor",
        "controlTextColor", "disabledControlTextColor", "controlColor",
        "linkColor", "placeholderTextColor", "controlAccentColor",
        // QMacPaletteMap static initialization in Qt 6.8.x
        "headerTextColor", "textColor", "labelColor",
        // role-specific palette paths
        "selectedMenuItemTextColor", "selectedContentBackgroundColor",
        "unemphasizedSelectedTextColor", "alternateSelectedControlTextColor",
    };
    for (NSUInteger index = 0; index < sizeof(selectors) / sizeof(selectors[0]); ++index) {
        if (MosaicQtPaletteColorContractIsValid(colorClass, selectors[index])) continue;
        fprintf(stderr,
                "[MosaicAppKit] invalid/nonpersistent Qt palette color contract: +[%s %s]\n",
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

typedef struct MosaicQtBootstrapMethodContract {
    const char* className;
    const char* selectorName;
    const char* exactTypes;
    BOOL classMethod;
} MosaicQtBootstrapMethodContract;

static BOOL MosaicQtBootstrapMethodMatches(const MosaicQtBootstrapMethodContract* contract,
                                           BOOL diagnostics) {
    Class cls = objc_getClass(contract->className);
    if (cls == Nil) {
        fprintf(stderr, "[MosaicAppKit] bootstrap contract missing class=%s\n",
                contract->className);
        return NO;
    }
    SEL selector = sel_registerName(contract->selectorName);
    Method method = contract->classMethod
        ? class_getClassMethod(cls, selector)
        : class_getInstanceMethod(cls, selector);
    if (method == NULL) {
        fprintf(stderr,
                "[MosaicAppKit] bootstrap contract missing class=%s selector=%c[%s %s]\n",
                contract->className,
                contract->classMethod ? '+' : '-',
                contract->className,
                contract->selectorName);
        return NO;
    }
    const char* actual = method_getTypeEncoding(method);
    if (contract->exactTypes != NULL &&
        (actual == NULL || strcmp(actual, contract->exactTypes) != 0)) {
        fprintf(stderr,
                "[MosaicAppKit] bootstrap ABI mismatch class=%s selector=%s expected=%s actual=%s\n",
                contract->className, contract->selectorName,
                contract->exactTypes, actual != NULL ? actual : "<null>");
        return NO;
    }
    if (diagnostics) {
        fprintf(stderr,
                "[MosaicAppKit] bootstrap contract ok class=%s selector=%c[%s %s] abi=%s\n",
                contract->className,
                contract->classMethod ? '+' : '-',
                contract->className,
                contract->selectorName,
                actual != NULL ? actual : "<null>");
    }
    return YES;
}

static void MosaicQtPreflightBootstrapContracts(void) {
    // Only lock exact encodings for scalar/object methods whose arm64 ABI is
    // stable and already part of Mosaic's explicit contract. Struct-returning
    // geometry methods are checked for presence but not string-identical type
    // encodings because SDK typedef spelling can legitimately vary.
    static const MosaicQtBootstrapMethodContract contracts[] = {
        {"NSApplication", "sharedApplication", "@@:", YES},
        {"NSApplication", "effectiveAppearance", "@@:", NO},
        {"NSApplication", "setServicesMenu:", "v@:@", NO},
        {"NSAppearance", "currentAppearance", "@@:", YES},
        {"NSColor", "controlTextColor", "@@:", YES},
        {"NSColor", "alternatingContentBackgroundColors", "@@:", YES},
        {"NSWindow", "backingScaleFactor", "d@:", NO},
        {"NSView", "bounds", NULL, NO},
        {"NSView", "convertRectToBacking:", NULL, NO},
        {"NSOpenGLPixelFormat", "numberOfVirtualScreens", "i@:", NO},
        {"NSOpenGLPixelFormat", "getValues:forAttribute:forVirtualScreen:", "v@:^iIi", NO},
        {"NSOpenGLContext", "currentVirtualScreen", "i@:", NO},
        {"NSOpenGLContext", "setCurrentVirtualScreen:", "v@:i", NO},
        {"NSOpenGLContext", "pixelFormat", "@@:", NO},
        {"NSOpenGLContext", "makeCurrentContext", "v@:", NO},
        {"NSOpenGLContext", "setView:", "v@:@", NO},
    };

    const BOOL diagnostics = getenv("MOSAIC_DIAGNOSTICS") != NULL;
    NSUInteger failures = 0;
    for (NSUInteger index = 0; index < sizeof(contracts) / sizeof(contracts[0]); ++index) {
        if (!MosaicQtBootstrapMethodMatches(&contracts[index], diagnostics)) ++failures;
    }
    if (diagnostics || failures != 0) {
        fprintf(stderr,
                "[MosaicAppKit] Qt Cocoa bootstrap preflight contracts=%lu failures=%lu\n",
                (unsigned long)(sizeof(contracts) / sizeof(contracts[0])),
                (unsigned long)failures);
        fflush(stderr);
    }
}

@interface MOSAICQtPaletteCompatibilityInstaller : NSObject
@end

@implementation MOSAICQtPaletteCompatibilityInstaller
+ (void)load {
    Class colorClass = NSClassFromString(@"NSColor");
    if (getenv("MOSAIC_DIAGNOSTICS") != NULL) {
        fprintf(stderr, "[MosaicQtColors] installer load NSColor=%p\n", colorClass);
        fflush(stderr);
    }
    if (colorClass == Nil) return;

    // Install stable, process-lifetime system color getters before qcocoa stores
    // their raw pointers in its static QMacPaletteMap.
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
    MosaicQtInstallClassMethod(colorClass, "alternatingContentBackgroundColors",
                              (IMP)MosaicQtAlternatingBackgroundColors, "@@:");

    Class colorSpaceClass = NSClassFromString(@"NSColorSpace");
    if (colorSpaceClass != Nil &&
        ![colorSpaceClass respondsToSelector:sel_registerName("genericCMYKColorSpace")]) {
        MosaicQtInstallClassMethod(colorSpaceClass, "genericCMYKColorSpace",
                                  (IMP)MosaicQtGenericCMYKColorSpace, "@@:");
    }

    MosaicQtValidatePaletteColorContracts(colorClass);
    MosaicQtPreflightBootstrapContracts();
    if (getenv("MOSAIC_DIAGNOSTICS") != NULL) {
        const char* selectors[] = {
            "controlTextColor", "disabledControlTextColor", "headerTextColor", "textColor",
            "windowBackgroundColor", "alternatingContentBackgroundColors"
        };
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
