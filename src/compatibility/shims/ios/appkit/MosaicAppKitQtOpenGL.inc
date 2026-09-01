/*
 * Mosaic — Qt/Cocoa NSOpenGL compatibility completion
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: stateful NSOpenGLContext/NSOpenGLPixelFormat APIs required by Qt Cocoa.
 * Changelog:
 * - 2026-08-29 — match Qt 6.8 pixel-format, virtual-screen and context queries.
 * - 2026-08-29 — complete context, pixel-format and virtual-screen query surfaces.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdint.h>

/*
 * AppKit is unavailable in the iOS SDK, so keep the ABI values queried by Qt
 * local to the shim. These are stable NSOpenGLPixelFormatAttribute and
 * NSOpenGLContextParameter values from the macOS AppKit ABI.
 */
enum {
    MosaicNSOpenGLPFAAllRenderers = 1,
    MosaicNSOpenGLPFATripleBuffer = 3,
    MosaicNSOpenGLPFADoubleBuffer = 5,
    MosaicNSOpenGLPFAStereo = 6,
    MosaicNSOpenGLPFAAuxBuffers = 7,
    MosaicNSOpenGLPFAColorSize = 8,
    MosaicNSOpenGLPFAAlphaSize = 11,
    MosaicNSOpenGLPFADepthSize = 12,
    MosaicNSOpenGLPFAStencilSize = 13,
    MosaicNSOpenGLPFAAccumSize = 14,
    MosaicNSOpenGLPFAMinimumPolicy = 51,
    MosaicNSOpenGLPFAMaximumPolicy = 52,
    MosaicNSOpenGLPFAOffScreen = 53,
    MosaicNSOpenGLPFAFullScreen = 54,
    MosaicNSOpenGLPFASampleBuffers = 55,
    MosaicNSOpenGLPFASamples = 56,
    MosaicNSOpenGLPFAAuxDepthStencil = 57,
    MosaicNSOpenGLPFAColorFloat = 58,
    MosaicNSOpenGLPFAMultisample = 59,
    MosaicNSOpenGLPFASupersample = 60,
    MosaicNSOpenGLPFASampleAlpha = 61,
    MosaicNSOpenGLPFARendererID = 70,
    MosaicNSOpenGLPFASingleRenderer = 71,
    MosaicNSOpenGLPFANoRecovery = 72,
    MosaicNSOpenGLPFAAccelerated = 73,
    MosaicNSOpenGLPFAClosestPolicy = 74,
    MosaicNSOpenGLPFARobust = 75,
    MosaicNSOpenGLPFABackingStore = 76,
    MosaicNSOpenGLPFAMPSafe = 78,
    MosaicNSOpenGLPFAWindow = 80,
    MosaicNSOpenGLPFAMultiScreen = 81,
    MosaicNSOpenGLPFACompliant = 83,
    MosaicNSOpenGLPFAScreenMask = 84,
    MosaicNSOpenGLPFAPixelBuffer = 90,
    MosaicNSOpenGLPFARemotePixelBuffer = 91,
    MosaicNSOpenGLPFAAllowOfflineRenderers = 96,
    MosaicNSOpenGLPFAAcceleratedCompute = 97,
    MosaicNSOpenGLPFAOpenGLProfile = 99,
    MosaicNSOpenGLPFAVirtualScreenCount = 128,
};

enum {
    MosaicNSOpenGLCPSwapRectangle = 200,
    MosaicNSOpenGLCPSwapRectangleEnable = 201,
    MosaicNSOpenGLCPRasterizationEnable = 221,
    MosaicNSOpenGLCPSwapInterval = 222,
    MosaicNSOpenGLCPSurfaceOrder = 235,
    MosaicNSOpenGLCPSurfaceOpacity = 236,
    MosaicNSOpenGLCPSurfaceBackingSize = 304,
    MosaicNSOpenGLCPReclaimResources = 308,
    MosaicNSOpenGLCPCurrentRendererID = 309,
    MosaicNSOpenGLCPGPUVertexProcessing = 310,
    MosaicNSOpenGLCPGPUFragmentProcessing = 311,
    MosaicNSOpenGLCPHasDrawable = 314,
    MosaicNSOpenGLCPMPSwapsInFlight = 315,
};

enum {
    MosaicNSOpenGLProfileVersionLegacy = 0x1000,
    MosaicNSOpenGLProfileVersion3_2Core = 0x3200,
    MosaicNSOpenGLProfileVersion4_1Core = 0x4100,
};

extern BOOL MosaicOpenGLContextMakeCurrent(void* context);
extern void MosaicOpenGLContextFlush(void* context);
extern void MosaicOpenGLContextUpdate(void* context);
extern void MosaicOpenGLContextSetValues(void* context, const int* values, NSInteger parameter);

static char kMosaicOpenGLPixelAttributesKey;
static char kMosaicOpenGLContextPixelFormatKey;
static char kMosaicOpenGLContextShareKey;
static char kMosaicOpenGLContextViewKey;
static char kMosaicOpenGLContextParametersKey;
static char kMosaicOpenGLContextVirtualScreenKey;
static NSString* const kMosaicCurrentOpenGLContextThreadKey = @"dev.mosaic.appkit.currentNSOpenGLContext";

static BOOL MosaicOpenGLPixelAttributeConsumesValue(uint32_t attribute) {
    switch (attribute) {
        case MosaicNSOpenGLPFAAuxBuffers:
        case MosaicNSOpenGLPFAColorSize:
        case MosaicNSOpenGLPFAAlphaSize:
        case MosaicNSOpenGLPFADepthSize:
        case MosaicNSOpenGLPFAStencilSize:
        case MosaicNSOpenGLPFAAccumSize:
        case MosaicNSOpenGLPFASampleBuffers:
        case MosaicNSOpenGLPFASamples:
        case MosaicNSOpenGLPFARendererID:
        case MosaicNSOpenGLPFAScreenMask:
        case MosaicNSOpenGLPFAOpenGLProfile:
            return YES;
        default:
            return NO;
    }
}

static NSMutableDictionary<NSNumber*, NSNumber*>* MosaicOpenGLParsePixelAttributes(const uint32_t* attributes) {
    NSMutableDictionary<NSNumber*, NSNumber*>* values = [NSMutableDictionary dictionary];
    if (attributes == NULL) return values;

    /* A malformed guest list must not make the compatibility layer walk forever. */
    for (NSUInteger index = 0; index < 256;) {
        const uint32_t attribute = attributes[index++];
        if (attribute == 0) break;
        uint32_t value = 1;
        if (MosaicOpenGLPixelAttributeConsumesValue(attribute) && index < 256) {
            value = attributes[index++];
        }
        values[@(attribute)] = @(value);
    }
    return values;
}

static int MosaicOpenGLDefaultPixelAttribute(NSInteger attribute) {
    switch (attribute) {
        case MosaicNSOpenGLPFATripleBuffer: return 0;
        case MosaicNSOpenGLPFADoubleBuffer: return 1;
        case MosaicNSOpenGLPFAStereo: return 0;
        case MosaicNSOpenGLPFAAuxBuffers: return 0;
        /* Qt expects the driver's realized RGBA color size here, not only RGB. */
        case MosaicNSOpenGLPFAColorSize: return 32;
        case MosaicNSOpenGLPFAAlphaSize: return 8;
        case MosaicNSOpenGLPFADepthSize: return 24;
        case MosaicNSOpenGLPFAStencilSize: return 8;
        case MosaicNSOpenGLPFAAccumSize: return 0;
        case MosaicNSOpenGLPFASampleBuffers: return 0;
        case MosaicNSOpenGLPFASamples: return 0;
        case MosaicNSOpenGLPFAAccelerated: return 1;
        case MosaicNSOpenGLPFACompliant: return 1;
        case MosaicNSOpenGLPFAWindow: return 1;
        /* Mosaic exposes one renderer capable of driving the single virtual display. */
        case MosaicNSOpenGLPFAScreenMask: return -1;
        case MosaicNSOpenGLPFAOpenGLProfile: return MosaicNSOpenGLProfileVersion3_2Core;
        case MosaicNSOpenGLPFAVirtualScreenCount: return 1;
        default: return 0;
    }
}

static id MosaicOpenGLPixelFormatInit(id self, SEL _cmd, const uint32_t* attributes) {
    (void)_cmd;
    self = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("init"));
    if (self != nil) {
        objc_setAssociatedObject(self, &kMosaicOpenGLPixelAttributesKey,
                                 MosaicOpenGLParsePixelAttributes(attributes),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return self;
}

static void MosaicOpenGLPixelFormatGetValues(id self, SEL _cmd, int* values,
                                             NSInteger attribute,
                                             NSInteger virtualScreen) {
    (void)_cmd;
    if (values == NULL) return;
    if (virtualScreen != 0) {
        *values = 0;
        return;
    }

    NSDictionary* attributes = objc_getAssociatedObject(self, &kMosaicOpenGLPixelAttributesKey);
    NSNumber* explicitValue = [attributes isKindOfClass:NSDictionary.class]
        ? attributes[@(attribute)] : nil;
    int realizedValue = explicitValue != nil
        ? explicitValue.intValue
        : MosaicOpenGLDefaultPixelAttribute(attribute);

    /*
     * NSOpenGLPFAColorSize is a minimum request. A desktop driver realizes an
     * RGBA8888 drawable for the EAGL target, so report the realized 32-bit
     * buffer even if Qt requested 24 RGB bits. This keeps QSurfaceFormat at
     * 8/8/8 rather than incorrectly deriving 6/6/6 from the request.
     */
    if (attribute == MosaicNSOpenGLPFAColorSize && realizedValue < 32)
        realizedValue = 32;
    if (attribute == MosaicNSOpenGLPFAScreenMask)
        realizedValue = -1;

    *values = realizedValue;
}

static NSInteger MosaicOpenGLPixelFormatVirtualScreens(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return 1;
}

static void* MosaicOpenGLPixelFormatCGLObject(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NULL;
}

static id MosaicOpenGLDefaultPixelFormat(void) {
    Class pixelFormatClass = NSClassFromString(@"NSOpenGLPixelFormat");
    if (pixelFormatClass == Nil) return nil;
    const uint32_t attributes[] = {
        MosaicNSOpenGLPFADoubleBuffer,
        MosaicNSOpenGLPFAAccelerated,
        MosaicNSOpenGLPFAColorSize, 24,
        MosaicNSOpenGLPFAAlphaSize, 8,
        MosaicNSOpenGLPFADepthSize, 24,
        MosaicNSOpenGLPFAStencilSize, 8,
        MosaicNSOpenGLPFAOpenGLProfile, MosaicNSOpenGLProfileVersion3_2Core,
        0
    };
    id instance = ((id (*)(id, SEL))objc_msgSend)(pixelFormatClass, sel_registerName("alloc"));
    return MosaicOpenGLPixelFormatInit(instance, sel_registerName("initWithAttributes:"), attributes);
}

static NSMutableDictionary<NSNumber*, NSNumber*>* MosaicOpenGLContextParameters(id self) {
    NSMutableDictionary* values = objc_getAssociatedObject(self, &kMosaicOpenGLContextParametersKey);
    if (values == nil) {
        values = [NSMutableDictionary dictionary];
        values[@(MosaicNSOpenGLCPSwapInterval)] = @1;
        values[@(MosaicNSOpenGLCPRasterizationEnable)] = @1;
        values[@(MosaicNSOpenGLCPSurfaceOrder)] = @1;
        values[@(MosaicNSOpenGLCPSurfaceOpacity)] = @1;
        values[@(MosaicNSOpenGLCPHasDrawable)] = @0;
        objc_setAssociatedObject(self, &kMosaicOpenGLContextParametersKey,
                                 values, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return values;
}

static id MosaicOpenGLContextInit(id self, SEL _cmd, id format, id shareContext) {
    (void)_cmd;
    self = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("init"));
    if (self != nil) {
        objc_setAssociatedObject(self, &kMosaicOpenGLContextPixelFormatKey,
                                 format ?: MosaicOpenGLDefaultPixelFormat(),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(self, &kMosaicOpenGLContextShareKey,
                                 shareContext, OBJC_ASSOCIATION_ASSIGN);
        objc_setAssociatedObject(self, &kMosaicOpenGLContextVirtualScreenKey,
                                 @0, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        (void)MosaicOpenGLContextParameters(self);
    }
    return self;
}

static id MosaicOpenGLContextCurrent(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NSThread.currentThread.threadDictionary[kMosaicCurrentOpenGLContextThreadKey];
}

static void MosaicOpenGLContextClearCurrent(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    [NSThread.currentThread.threadDictionary removeObjectForKey:kMosaicCurrentOpenGLContextThreadKey];

    Class eaglClass = NSClassFromString(@"EAGLContext");
    SEL selector = sel_registerName("setCurrentContext:");
    if (eaglClass != Nil && [eaglClass respondsToSelector:selector]) {
        ((BOOL (*)(id, SEL, id))objc_msgSend)(eaglClass, selector, nil);
    }
}

static id MosaicOpenGLContextPixelFormat(id self, SEL _cmd) {
    (void)_cmd;
    id format = objc_getAssociatedObject(self, &kMosaicOpenGLContextPixelFormatKey);
    if (format == nil) {
        format = MosaicOpenGLDefaultPixelFormat();
        objc_setAssociatedObject(self, &kMosaicOpenGLContextPixelFormatKey,
                                 format, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return format;
}

static id MosaicOpenGLContextShareContext(id self, SEL _cmd) {
    (void)_cmd;
    return objc_getAssociatedObject(self, &kMosaicOpenGLContextShareKey);
}

static void MosaicOpenGLContextSetView(id self, SEL _cmd, id view) {
    (void)_cmd;
    objc_setAssociatedObject(self, &kMosaicOpenGLContextViewKey,
                             view, OBJC_ASSOCIATION_ASSIGN);
    MosaicOpenGLContextParameters(self)[@(MosaicNSOpenGLCPHasDrawable)] = @(view != nil);
}

static id MosaicOpenGLContextView(id self, SEL _cmd) {
    (void)_cmd;
    return objc_getAssociatedObject(self, &kMosaicOpenGLContextViewKey);
}

static void MosaicOpenGLContextMakeCurrentIMP(id self, SEL _cmd) {
    (void)_cmd;
    if (MosaicOpenGLContextMakeCurrent((__bridge void*)self)) {
        NSThread.currentThread.threadDictionary[kMosaicCurrentOpenGLContextThreadKey] = self;
    } else {
        [NSThread.currentThread.threadDictionary
            removeObjectForKey:kMosaicCurrentOpenGLContextThreadKey];
    }
}

static void MosaicOpenGLContextUpdateIMP(id self, SEL _cmd) {
    (void)_cmd;
    MosaicOpenGLContextUpdate((__bridge void*)self);
}

static void MosaicOpenGLContextFlushIMP(id self, SEL _cmd) {
    (void)_cmd;
    MosaicOpenGLContextFlush((__bridge void*)self);
}

static void MosaicOpenGLContextSetValuesIMP(id self, SEL _cmd,
                                            const int* values,
                                            NSInteger parameter) {
    (void)_cmd;
    if (values == NULL) return;
    MosaicOpenGLContextParameters(self)[@(parameter)] = @(*values);
    MosaicOpenGLContextSetValues((__bridge void*)self, values, parameter);
}

static int MosaicOpenGLDefaultContextParameter(NSInteger parameter) {
    switch (parameter) {
        case MosaicNSOpenGLCPRasterizationEnable: return 1;
        case MosaicNSOpenGLCPSwapInterval: return 1;
        case MosaicNSOpenGLCPSurfaceOrder: return 1;
        case MosaicNSOpenGLCPSurfaceOpacity: return 1;
        case MosaicNSOpenGLCPCurrentRendererID: return 0;
        case MosaicNSOpenGLCPGPUVertexProcessing: return 1;
        case MosaicNSOpenGLCPGPUFragmentProcessing: return 1;
        case MosaicNSOpenGLCPHasDrawable: return 0;
        case MosaicNSOpenGLCPMPSwapsInFlight: return 1;
        default: return 0;
    }
}

static void MosaicOpenGLContextGetValuesIMP(id self, SEL _cmd,
                                            int* values,
                                            NSInteger parameter) {
    (void)_cmd;
    if (values == NULL) return;
    NSNumber* explicitValue = MosaicOpenGLContextParameters(self)[@(parameter)];
    *values = explicitValue != nil
        ? explicitValue.intValue
        : MosaicOpenGLDefaultContextParameter(parameter);
}

static NSInteger MosaicOpenGLContextCurrentVirtualScreen(id self, SEL _cmd) {
    (void)_cmd;
    NSNumber* screen = objc_getAssociatedObject(self, &kMosaicOpenGLContextVirtualScreenKey);
    return screen != nil ? screen.integerValue : 0;
}

static void MosaicOpenGLContextSetCurrentVirtualScreen(id self, SEL _cmd, NSInteger screen) {
    (void)_cmd;
    (void)screen;
    /* The EAGL-backed Mosaic surface exposes one virtual screen only. */
    objc_setAssociatedObject(self, &kMosaicOpenGLContextVirtualScreenKey,
                             @0, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static void MosaicOpenGLContextClearDrawable(id self, SEL _cmd) {
    (void)_cmd;
    objc_setAssociatedObject(self, &kMosaicOpenGLContextViewKey, nil,
                             OBJC_ASSOCIATION_ASSIGN);
    MosaicOpenGLContextParameters(self)[@(MosaicNSOpenGLCPHasDrawable)] = @0;
}

static void* MosaicOpenGLContextCGLObject(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NULL;
}

static void MosaicOpenGLContextNoop(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
}

static BOOL MosaicOpenGLContextIsCurrent(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicOpenGLContextCurrent(Nil, NULL) == self;
}

static void MosaicOpenGLInstallInstanceMethod(Class cls, const char* name,
                                               IMP implementation,
                                               const char* types,
                                               BOOL replaceExisting) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(name);
    Method method = class_getInstanceMethod(cls, selector);
    if (method != NULL && replaceExisting) {
        class_replaceMethod(cls, selector, implementation, types);
    } else if (method == NULL) {
        class_addMethod(cls, selector, implementation, types);
    }
}

static void MosaicOpenGLInstallClassMethod(Class cls, const char* name,
                                           IMP implementation,
                                           const char* types) {
    if (cls == Nil) return;
    Class meta = object_getClass(cls);
    SEL selector = sel_registerName(name);
    Method method = class_getClassMethod(cls, selector);
    if (method != NULL) {
        class_replaceMethod(meta, selector, implementation, types);
    } else {
        class_addMethod(meta, selector, implementation, types);
    }
}

@interface MOSAICQtOpenGLCompatibilityInstaller : NSObject
@end

@implementation MOSAICQtOpenGLCompatibilityInstaller
+ (void)load {
    Class pixelFormat = NSClassFromString(@"NSOpenGLPixelFormat");
    MosaicOpenGLInstallInstanceMethod(pixelFormat, "initWithAttributes:",
        (IMP)MosaicOpenGLPixelFormatInit, "@@:r^I", YES);
    MosaicOpenGLInstallInstanceMethod(pixelFormat, "getValues:forAttribute:forVirtualScreen:",
        (IMP)MosaicOpenGLPixelFormatGetValues, "v@:^iqq", YES);
    MosaicOpenGLInstallInstanceMethod(pixelFormat, "numberOfVirtualScreens",
        (IMP)MosaicOpenGLPixelFormatVirtualScreens, "q@:", YES);
    MosaicOpenGLInstallInstanceMethod(pixelFormat, "CGLPixelFormatObj",
        (IMP)MosaicOpenGLPixelFormatCGLObject, "^v@:", YES);

    Class context = NSClassFromString(@"NSOpenGLContext");
    MosaicOpenGLInstallClassMethod(context, "currentContext",
        (IMP)MosaicOpenGLContextCurrent, "@@:");
    MosaicOpenGLInstallClassMethod(context, "clearCurrentContext",
        (IMP)MosaicOpenGLContextClearCurrent, "v@:");

    MosaicOpenGLInstallInstanceMethod(context, "initWithFormat:shareContext:",
        (IMP)MosaicOpenGLContextInit, "@@:@@", YES);
    MosaicOpenGLInstallInstanceMethod(context, "pixelFormat",
        (IMP)MosaicOpenGLContextPixelFormat, "@@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "shareContext",
        (IMP)MosaicOpenGLContextShareContext, "@@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "setView:",
        (IMP)MosaicOpenGLContextSetView, "v@:@", YES);
    MosaicOpenGLInstallInstanceMethod(context, "view",
        (IMP)MosaicOpenGLContextView, "@@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "makeCurrentContext",
        (IMP)MosaicOpenGLContextMakeCurrentIMP, "v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "update",
        (IMP)MosaicOpenGLContextUpdateIMP, "v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "flushBuffer",
        (IMP)MosaicOpenGLContextFlushIMP, "v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "setValues:forParameter:",
        (IMP)MosaicOpenGLContextSetValuesIMP, "v@:r^iq", YES);
    MosaicOpenGLInstallInstanceMethod(context, "getValues:forParameter:",
        (IMP)MosaicOpenGLContextGetValuesIMP, "v@:^iq", YES);
    MosaicOpenGLInstallInstanceMethod(context, "currentVirtualScreen",
        (IMP)MosaicOpenGLContextCurrentVirtualScreen, "q@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "setCurrentVirtualScreen:",
        (IMP)MosaicOpenGLContextSetCurrentVirtualScreen, "v@:q", YES);
    MosaicOpenGLInstallInstanceMethod(context, "clearDrawable",
        (IMP)MosaicOpenGLContextClearDrawable, "v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "CGLContextObj",
        (IMP)MosaicOpenGLContextCGLObject, "^v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "setFullScreen",
        (IMP)MosaicOpenGLContextNoop, "v@:", YES);
    MosaicOpenGLInstallInstanceMethod(context, "isCurrentContext",
        (IMP)MosaicOpenGLContextIsCurrent, "B@:", YES);
}
@end
