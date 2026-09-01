/*
 * Mosaic — Qt/Cocoa OpenGL semantic patch layer
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: post-ABI semantic wrappers that bind NSOpenGLContext identity,
 * sharing and drawable state to the per-context GLES backend.
 * Changelog:
 * - 2026-08-30 — validate final Qt NSOpenGL selector ABIs after all patches are installed.
 * - 2026-08-30 — initial per-context semantic wrappers and fail-closed queries.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void MosaicOpenGLContextConfigure(void* context, void* shareContext);
extern void MosaicOpenGLContextClearCurrentTarget(void);
extern void MosaicOpenGLContextSetDrawableSize(void* context, double width, double height);

static IMP MosaicSemanticOpenGLOriginalInit;
static IMP MosaicSemanticOpenGLOriginalSetView;
static IMP MosaicSemanticOpenGLOriginalUpdate;
static IMP MosaicSemanticOpenGLOriginalGetValues;
static IMP MosaicSemanticOpenGLOriginalSetVirtualScreen;

static BOOL MosaicSemanticOpenGLKnownContextParameter(NSInteger parameter) {
    switch (parameter) {
        case MosaicNSOpenGLCPRasterizationEnable:
        case MosaicNSOpenGLCPSwapInterval:
        case MosaicNSOpenGLCPSurfaceOrder:
        case MosaicNSOpenGLCPSurfaceOpacity:
        case MosaicNSOpenGLCPCurrentRendererID:
        case MosaicNSOpenGLCPGPUVertexProcessing:
        case MosaicNSOpenGLCPGPUFragmentProcessing:
        case MosaicNSOpenGLCPHasDrawable:
        case MosaicNSOpenGLCPMPSwapsInFlight:
            return YES;
        default:
            return NO;
    }
}

static void MosaicSemanticOpenGLSyncDrawableSize(id context) {
    id view = objc_getAssociatedObject(context, &kMosaicOpenGLContextViewKey);
    if (view == nil || ![view respondsToSelector:sel_registerName("bounds")]) return;
    CGRect bounds = ((CGRect (*)(id, SEL))objc_msgSend)(view, sel_registerName("bounds"));
    if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0) return;
    MosaicOpenGLContextSetDrawableSize((__bridge void*)context,
                                       bounds.size.width, bounds.size.height);
}

static id MosaicSemanticOpenGLContextInit(id self, SEL selector,
                                          id format, id shareContext) {
    if (MosaicSemanticOpenGLOriginalInit == NULL) return nil;
    typedef id (*InitFn)(id, SEL, id, id);
    id result = ((InitFn)MosaicSemanticOpenGLOriginalInit)(self, selector, format, shareContext);
    if (result != nil) {
        // The semantic wrapper owns a strong share-context relation even though
        // the legacy surface used an assign association. EAGL then materializes
        // the same relationship as a real sharegroup.
        objc_setAssociatedObject(result, &kMosaicOpenGLContextShareKey,
                                 shareContext, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        MosaicOpenGLContextConfigure((__bridge void*)result,
                                     (__bridge void*)shareContext);
    }
    return result;
}

static void MosaicSemanticOpenGLSetView(id self, SEL selector, id view) {
    if (MosaicSemanticOpenGLOriginalSetView != NULL) {
        typedef void (*SetViewFn)(id, SEL, id);
        ((SetViewFn)MosaicSemanticOpenGLOriginalSetView)(self, selector, view);
    }
    MosaicSemanticOpenGLSyncDrawableSize(self);
}

static void MosaicSemanticOpenGLUpdate(id self, SEL selector) {
    MosaicSemanticOpenGLSyncDrawableSize(self);
    if (MosaicSemanticOpenGLOriginalUpdate != NULL) {
        typedef void (*UpdateFn)(id, SEL);
        ((UpdateFn)MosaicSemanticOpenGLOriginalUpdate)(self, selector);
    }
}

static void MosaicSemanticOpenGLGetValues(id self, SEL selector,
                                          int* values, NSInteger parameter) {
    if (values == NULL) return;
    if (!MosaicSemanticOpenGLKnownContextParameter(parameter)) {
        fprintf(stderr,
                "[MosaicSemantic] execution fault -[NSOpenGLContext getValues:forParameter:] "
                "reason=unsupported parameter %ld\n",
                (long)parameter);
        fflush(stderr);
        // This API has no status result. Preserve caller memory instead of
        // fabricating zero; the fault identifies the missing semantic contract.
        return;
    }
    if (MosaicSemanticOpenGLOriginalGetValues != NULL) {
        typedef void (*GetValuesFn)(id, SEL, int*, NSInteger);
        ((GetValuesFn)MosaicSemanticOpenGLOriginalGetValues)(self, selector, values, parameter);
    }
}

static void MosaicSemanticOpenGLSetVirtualScreen(id self, SEL selector, int32_t screen) {
    if (screen != 0) {
        fprintf(stderr,
                "[MosaicSemantic] execution fault -[NSOpenGLContext setCurrentVirtualScreen:] "
                "reason=virtual screen %d unavailable\n",
                screen);
        fflush(stderr);
        return;
    }
    if (MosaicSemanticOpenGLOriginalSetVirtualScreen != NULL) {
        typedef void (*SetVirtualScreenFn)(id, SEL, int32_t);
        ((SetVirtualScreenFn)MosaicSemanticOpenGLOriginalSetVirtualScreen)(self, selector, screen);
    }
}

static void MosaicSemanticOpenGLClearCurrent(id self, SEL selector) {
    (void)self;
    (void)selector;
    [NSThread.currentThread.threadDictionary
        removeObjectForKey:kMosaicCurrentOpenGLContextThreadKey];
    MosaicOpenGLContextClearCurrentTarget();
}

static IMP MosaicSemanticOpenGLReplaceInstanceMethod(Class cls, SEL selector, IMP replacement) {
    if (cls == Nil || selector == NULL || replacement == NULL) return NULL;
    Method method = class_getInstanceMethod(cls, selector);
    if (method == NULL) return NULL;
    IMP previous = method_getImplementation(method);
    class_replaceMethod(cls, selector, replacement, method_getTypeEncoding(method));
    return previous;
}

typedef struct MosaicQtOpenGLABIContract {
    Class cls;
    const char* selectorName;
    const char* expectedTypes;
    BOOL classMethod;
} MosaicQtOpenGLABIContract;

static BOOL MosaicQtOpenGLValidateMethod(const MosaicQtOpenGLABIContract* contract,
                                         BOOL diagnostics) {
    if (contract->cls == Nil) return NO;
    SEL selector = sel_registerName(contract->selectorName);
    Method method = contract->classMethod
        ? class_getClassMethod(contract->cls, selector)
        : class_getInstanceMethod(contract->cls, selector);
    if (method == NULL) {
        fprintf(stderr,
                "[MosaicAppKit] NSOpenGL contract missing class=%s selector=%c[%s %s]\n",
                class_getName(contract->cls), contract->classMethod ? '+' : '-',
                class_getName(contract->cls), contract->selectorName);
        return NO;
    }
    const char* actual = method_getTypeEncoding(method);
    if (actual == NULL || strcmp(actual, contract->expectedTypes) != 0) {
        fprintf(stderr,
                "[MosaicAppKit] NSOpenGL ABI mismatch class=%s selector=%s expected=%s actual=%s\n",
                class_getName(contract->cls), contract->selectorName,
                contract->expectedTypes, actual != NULL ? actual : "<null>");
        return NO;
    }
    if (diagnostics) {
        fprintf(stderr,
                "[MosaicAppKit] NSOpenGL contract ok class=%s selector=%s abi=%s\n",
                class_getName(contract->cls), contract->selectorName, actual);
    }
    return YES;
}

static void MosaicQtOpenGLValidateFinalContracts(Class context) {
    Class pixelFormat = NSClassFromString(@"NSOpenGLPixelFormat");
    const MosaicQtOpenGLABIContract contracts[] = {
        {pixelFormat, "getValues:forAttribute:forVirtualScreen:", "v@:^iIi", NO},
        {pixelFormat, "numberOfVirtualScreens", "i@:", NO},
        {context, "currentVirtualScreen", "i@:", NO},
        {context, "setCurrentVirtualScreen:", "v@:i", NO},
        {context, "getValues:forParameter:", "v@:^iq", NO},
        {context, "setValues:forParameter:", "v@:r^iq", NO},
        {context, "pixelFormat", "@@:", NO},
        {context, "makeCurrentContext", "v@:", NO},
        {context, "setView:", "v@:@", NO},
        {context, "clearCurrentContext", "v@:", YES},
    };
    const BOOL diagnostics = getenv("MOSAIC_DIAGNOSTICS") != NULL;
    NSUInteger failures = 0;
    for (NSUInteger index = 0; index < sizeof(contracts) / sizeof(contracts[0]); ++index) {
        if (!MosaicQtOpenGLValidateMethod(&contracts[index], diagnostics)) ++failures;
    }
    if (diagnostics || failures != 0) {
        fprintf(stderr,
                "[MosaicAppKit] Qt NSOpenGL preflight contracts=%lu failures=%lu\n",
                (unsigned long)(sizeof(contracts) / sizeof(contracts[0])),
                (unsigned long)failures);
        fflush(stderr);
    }
}

@interface MOSAICQtOpenGLSemanticPatchInstaller : MOSAICQtOpenGLABIContractInstaller
@end

@implementation MOSAICQtOpenGLSemanticPatchInstaller
+ (void)load {
    Class context = NSClassFromString(@"NSOpenGLContext");
    if (context == Nil) return;

    MosaicSemanticOpenGLOriginalInit = MosaicSemanticOpenGLReplaceInstanceMethod(
        context, sel_registerName("initWithFormat:shareContext:"),
        (IMP)MosaicSemanticOpenGLContextInit);
    MosaicSemanticOpenGLOriginalSetView = MosaicSemanticOpenGLReplaceInstanceMethod(
        context, sel_registerName("setView:"), (IMP)MosaicSemanticOpenGLSetView);
    MosaicSemanticOpenGLOriginalUpdate = MosaicSemanticOpenGLReplaceInstanceMethod(
        context, sel_registerName("update"), (IMP)MosaicSemanticOpenGLUpdate);
    MosaicSemanticOpenGLOriginalGetValues = MosaicSemanticOpenGLReplaceInstanceMethod(
        context, sel_registerName("getValues:forParameter:"),
        (IMP)MosaicSemanticOpenGLGetValues);
    MosaicSemanticOpenGLOriginalSetVirtualScreen = MosaicSemanticOpenGLReplaceInstanceMethod(
        context, sel_registerName("setCurrentVirtualScreen:"),
        (IMP)MosaicSemanticOpenGLSetVirtualScreen);

    Class meta = object_getClass(context);
    SEL clearSelector = sel_registerName("clearCurrentContext");
    Method clearMethod = class_getClassMethod(context, clearSelector);
    if (meta != Nil && clearMethod != NULL) {
        class_replaceMethod(meta, clearSelector, (IMP)MosaicSemanticOpenGLClearCurrent,
                            method_getTypeEncoding(clearMethod));
    }

    MosaicQtOpenGLValidateFinalContracts(context);
}
@end
