/*
 * Mosaic — AppKit layer presentation surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: captures guest Core Animation backing-store images for UIKit presentation.
 * Changelog:
 * - 2026-08-29 — merge Qt/IOSurface capture fixes with generation-bound runner-slot frame storage.
 * - 2026-08-28 — add a raster fallback for Qt Cocoa layer-backed windows.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <IOSurface/IOSurfaceRef.h>
#import <QuartzCore/QuartzCore.h>

#import "MosaicAppKitCompatPrivate.h"

#include <objc/runtime.h>
#include <objc/message.h>
#include <dlfcn.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static NSHashTable<CALayer*>* MosaicGuestLayers;
static NSObject* MosaicGuestLayersLock;
static atomic_int MosaicLayerEncodeBusy;
static BOOL MosaicLayerCaptureLogged;
static BOOL MosaicLayerImageLogged;
static BOOL MosaicLayerNoImageLogged;
static BOOL MosaicLayerDisplayLogged;
static BOOL MosaicLayerNeedsDisplayLogged;
static BOOL MosaicSurfaceCaptureLogged;
static BOOL MosaicCAImageQueueCaptureLogged;
static BOOL MosaicManualDisplayDiagnosticLogged;
static atomic_int MosaicSetViewsNeedDisplayHits;
static atomic_int MosaicQtCallbackDiagnostics;
static atomic_int MosaicManualDisplayBusy;
static NSObject* MosaicTrackedSurfacesLock;
static IOSurfaceRef MosaicTrackedSurfaces[64];
static size_t MosaicTrackedSurfaceCount;
static NSTimer* MosaicGuestDisplayRetryTimer;

typedef void (*MosaicLayerSetContentsFunction)(id, SEL, id);
static MosaicLayerSetContentsFunction MosaicOriginalSetContents;

static void MosaicPublishLayerImage(CGImageRef image);
static void MosaicCaptureIOSurface(IOSurfaceRef surface);
static void MosaicCaptureCAImageQueue(id contents);
static void MosaicSetContents(id layer, SEL selector, id contents);
static void MosaicSetViewsNeedDisplay(id window, SEL selector, BOOL needsDisplay);
static void MosaicInstallWindowFlushCapture(id window);
static void MosaicCaptureTrackedSurfaceForLayer(CALayer* layer);
static void MosaicInitializeLayerRegistry(void);
static void MosaicRequestGuestLayerDisplay(CALayer* layer);

// Qt's private QNSView asks AppKit whether a view (or one of its ancestors)
// is hidden before it paints. UIKit does not expose that AppKit-only helper,
// and QNSView is not an instance of our NSView compatibility class, so normal
// NSView method shims cannot satisfy the message. Install this small method
// directly on the concrete Qt view class when the guest layer is registered.
static BOOL MosaicIsHiddenOrHasHiddenAncestor(id view, SEL selector) {
    (void)selector;
    if (view == nil) {
        return NO;
    }

    SEL hiddenSelector = sel_registerName("isHidden");
    Method hiddenMethod = class_getInstanceMethod(object_getClass(view), hiddenSelector);
    if (hiddenMethod != NULL &&
        ((BOOL (*)(id, SEL))objc_msgSend)(view, hiddenSelector)) {
        return YES;
    }

    SEL superviewSelector = sel_registerName("superview");
    Method superviewMethod = class_getInstanceMethod(object_getClass(view), superviewSelector);
    if (superviewMethod == NULL) {
        return NO;
    }
    id superview = ((id (*)(id, SEL))objc_msgSend)(view, superviewSelector);
    if (superview == nil || superview == view) {
        return NO;
    }

    SEL hiddenAncestorSelector = sel_registerName("isHiddenOrHasHiddenAncestor");
    Method ancestorMethod = class_getInstanceMethod(object_getClass(superview),
                                                     hiddenAncestorSelector);
    return ancestorMethod != NULL &&
        ((BOOL (*)(id, SEL))objc_msgSend)(superview, hiddenAncestorSelector);
}

// QNSView configures an AppKit focus-ring style during modal/dialog window
// creation. iOS has no focus-ring rendering, but the selector must still be
// present on the concrete Qt view class or Cocoa raises an exception before
// the guest can finish constructing its first window.
static void MosaicSetFocusRingType(id view, SEL selector, NSInteger type) {
    (void)view;
    (void)selector;
    (void)type;
}

// Qt's QNSView also asks its native view for the owning NSWindow while
// finalising a backing-store update. The compatibility view is not an AppKit
// NSView subclass, so provide the single guest window tracked by the bridge.
static id MosaicQNSViewWindow(id view, SEL selector) {
    (void)view;
    (void)selector;
    return MosaicEventWindow;
}

static void MosaicQNSViewAddTrackingArea(id view, SEL selector, id area) {
    (void)view;
    (void)selector;
    (void)area;
}

static void MosaicQNSViewRemoveTrackingArea(id view, SEL selector, id area) {
    (void)view;
    (void)selector;
    (void)area;
}

static void MosaicQNSViewUpdateTrackingAreas(id view, SEL selector) {
    (void)view;
    (void)selector;
}

static id MosaicQNSViewTrackingAreas(id view, SEL selector) {
    (void)view;
    (void)selector;
    return @[];
}

static void MosaicQNSViewRegisterForDraggedTypes(id view, SEL selector, id types) {
    (void)view;
    (void)selector;
    (void)types;
}

static void MosaicQNSViewUnregisterDraggedTypes(id view, SEL selector) {
    (void)view;
    (void)selector;
}

static void MosaicQNSViewSetDraggingSourceOperationMask(id view,
                                                        SEL selector,
                                                        NSUInteger mask,
                                                        BOOL local) {
    (void)view;
    (void)selector;
    (void)mask;
    (void)local;
}

static void MosaicInstallHiddenAncestorSelector(id object) {
    if (object == nil) {
        return;
    }
    Class cls = object_getClass(object);
    if (cls == Nil) {
        return;
    }
    class_addMethod(cls,
                    sel_registerName("isHiddenOrHasHiddenAncestor"),
                    (IMP)MosaicIsHiddenOrHasHiddenAncestor,
                    "c@:");
    class_addMethod(cls,
                    sel_registerName("setFocusRingType:"),
                    (IMP)MosaicSetFocusRingType,
                    "v@:q");
    /*
     * QNSView is created by Qt and can inherit an AppKit `window` entry that
     * is only a forward declaration on iOS.  `class_addMethod` leaves such an
     * inherited/placeholder entry untouched, which still lets the message
     * reach NSObject's forwarding path.  Replace the concrete class entry so
     * the selector is guaranteed to resolve before Qt propagates layer
     * backing properties.
     */
    SEL windowSelector = sel_registerName("window");
    Method previousWindow = class_getInstanceMethod(cls, windowSelector);
    class_replaceMethod(cls, windowSelector, (IMP)MosaicQNSViewWindow, "@@:");
    if (previousWindow == NULL) {
        fprintf(stderr, "[MosaicLayer] window installed class=%s\n", class_getName(cls));
        fflush(stderr);
    }
    class_addMethod(cls,
                    sel_registerName("addTrackingArea:"),
                    (IMP)MosaicQNSViewAddTrackingArea,
                    "v@:@");
    class_addMethod(cls,
                    sel_registerName("removeTrackingArea:"),
                    (IMP)MosaicQNSViewRemoveTrackingArea,
                    "v@:@");
    class_addMethod(cls,
                    sel_registerName("updateTrackingAreas"),
                    (IMP)MosaicQNSViewUpdateTrackingAreas,
                    "v@:");
    class_addMethod(cls,
                    sel_registerName("trackingAreas"),
                    (IMP)MosaicQNSViewTrackingAreas,
                    "@@:");
    class_addMethod(cls,
                    sel_registerName("registerForDraggedTypes:"),
                    (IMP)MosaicQNSViewRegisterForDraggedTypes,
                    "v@:@");
    class_addMethod(cls,
                    sel_registerName("unregisterDraggedTypes"),
                    (IMP)MosaicQNSViewUnregisterDraggedTypes,
                    "v@:");
    class_addMethod(cls,
                    sel_registerName("setDraggingSourceOperationMask:forLocal:"),
                    (IMP)MosaicQNSViewSetDraggingSourceOperationMask,
                    "v@:@c");
}

static void MosaicInstallFocusRingSelectorForClass(Class cls) {
    if (cls == Nil) {
        return;
    }
    class_addMethod(cls,
                    sel_registerName("setFocusRingType:"),
                    (IMP)MosaicSetFocusRingType,
                    "v@:q");
}

static void MosaicRequestAllGuestLayerDisplays(void) {
    MosaicInitializeLayerRegistry();
    NSArray<CALayer*>* layers = nil;
    @synchronized (MosaicGuestLayersLock) {
        layers = MosaicGuestLayers.allObjects;
    }
    for (CALayer* layer in layers) {
        MosaicRequestGuestLayerDisplay(layer);
    }
}

static void MosaicScheduleGuestDisplayRetries(void) {
    if (MosaicGuestDisplayRetryTimer != nil) {
        return;
    }
    // Qt creates the QNSPanel first and only marks its QWindow exposed after
    // the native window has completed geometry/visibility setup. The first
    // synchronous callback therefore commonly observes isExposed == false.
    // A short run-loop timer retries the same callback while that transition
    // settles, including inside Qt's nested modal run loop.
    __block NSUInteger ticks = 0;
    NSTimer* timer = [NSTimer timerWithTimeInterval:0.25
                                               repeats:YES
                                                 block:^(NSTimer* timer) {
        MosaicRequestAllGuestLayerDisplays();
        ticks += 1;
        if (ticks >= 80) {
            [timer invalidate];
            MosaicGuestDisplayRetryTimer = nil;
        }
    }];
    MosaicGuestDisplayRetryTimer = timer;
    [[NSRunLoop currentRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
}

static void MosaicRequestGuestLayerDisplay(CALayer* layer) {
    int expected = 0;
    if (layer == nil || !MosaicIsGuestLayer(layer) ||
        !atomic_compare_exchange_strong(&MosaicManualDisplayBusy, &expected, 1)) {
        return;
    }
    void (^displayLayer)(void) = ^{
        @autoreleasepool {
            @try {
                id delegate = layer.delegate;
                SEL selector = @selector(displayLayer:);
                if (!MosaicManualDisplayDiagnosticLogged) {
                    MosaicManualDisplayDiagnosticLogged = YES;
                    fprintf(stderr,
                            "[MosaicLayer] displayLayer probe layer=%p delegate=%p class=%s responds=%d main=%d\n",
                            layer,
                            delegate,
                            object_getClass(delegate) != Nil
                                ? class_getName(object_getClass(delegate)) : "<nil>",
                            [delegate respondsToSelector:selector],
                            NSThread.isMainThread);
                    fflush(stderr);
                }
                if ([delegate respondsToSelector:selector]) {
                    static BOOL logged;
                    if (!logged) {
                        logged = YES;
                        fprintf(stderr, "[MosaicLayer] manual displayLayer bridge active delegate=%s\n",
                                object_getClass(delegate) != Nil
                                    ? class_getName(object_getClass(delegate)) : "<nil>");
                        fflush(stderr);
                    }
                    ((void (*)(id, SEL, CALayer*))objc_msgSend)(delegate, selector, layer);
                }
                MosaicCaptureCAImageQueue(layer.contents);
                MosaicCaptureTrackedSurfaceForLayer(layer);
            } @finally {
                atomic_store(&MosaicManualDisplayBusy, 0);
            }
        }
    };
    // The AOT extension invokes the guest entry point synchronously while
    // Qt owns a nested Cocoa event loop. That loop does not reliably drain
    // blocks queued onto dispatch_get_main_queue(); leaving the first request
    // queued would also leave MosaicManualDisplayBusy set forever and make
    // every later invalidation a no-op. Invoke the delegate at the call site
    // so the first expose cannot be lost. Qt's backing store callback is
    // re-entrant-safe here because MosaicManualDisplayBusy coalesces nested
    // invalidations.
    displayLayer();
}

typedef struct {
    Class layerClass;
    MosaicLayerSetContentsFunction original;
} MosaicLayerSetContentsHook;
static MosaicLayerSetContentsHook MosaicLayerSetContentsHooks[8];
static size_t MosaicLayerSetContentsHookCount;

static void MosaicInstallLayerContentsCapture(Class layerClass) {
    if (layerClass == Nil || MosaicLayerSetContentsHookCount >= 8) {
        return;
    }
    Method method = class_getInstanceMethod(layerClass, @selector(setContents:));
    if (method == NULL || method_getImplementation(method) == (IMP)MosaicSetContents) {
        return;
    }
    for (size_t index = 0; index < MosaicLayerSetContentsHookCount; ++index) {
        if (MosaicLayerSetContentsHooks[index].layerClass == layerClass) {
            return;
        }
    }
    MosaicLayerSetContentsHooks[MosaicLayerSetContentsHookCount++] = (MosaicLayerSetContentsHook){
        .layerClass = layerClass,
        .original = (MosaicLayerSetContentsFunction)method_getImplementation(method),
    };
    class_replaceMethod(layerClass, @selector(setContents:), (IMP)MosaicSetContents,
                        method_getTypeEncoding(method));
    fprintf(stderr, "[MosaicLayer] setContents installed class=%s original=%p\n",
            class_getName(layerClass), (void*)MosaicLayerSetContentsHooks[MosaicLayerSetContentsHookCount - 1].original);
    fflush(stderr);
}

static void MosaicInitializeLayerRegistry(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        MosaicGuestLayersLock = [NSObject new];
        MosaicGuestLayers = [NSHashTable weakObjectsHashTable];
    });
}

static void MosaicInitializeTrackedSurfaces(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        MosaicTrackedSurfacesLock = [NSObject new];
    });
}

static void MosaicTrackCreatedSurface(IOSurfaceRef surface) {
    if (surface == NULL) {
        return;
    }
    size_t width = IOSurfaceGetWidth(surface);
    size_t height = IOSurfaceGetHeight(surface);
    if (width < 64 || height < 64 || width > 4096 || height > 4096) {
        return;
    }
    MosaicInitializeTrackedSurfaces();
    @synchronized (MosaicTrackedSurfacesLock) {
        for (size_t index = 0; index < MosaicTrackedSurfaceCount; ++index) {
            if (MosaicTrackedSurfaces[index] == surface) {
                return;
            }
        }
        if (MosaicTrackedSurfaceCount == sizeof(MosaicTrackedSurfaces) /
                sizeof(MosaicTrackedSurfaces[0])) {
            CFRelease(MosaicTrackedSurfaces[0]);
            memmove(MosaicTrackedSurfaces,
                    MosaicTrackedSurfaces + 1,
                    (MosaicTrackedSurfaceCount - 1) * sizeof(MosaicTrackedSurfaces[0]));
            --MosaicTrackedSurfaceCount;
        }
        MosaicTrackedSurfaces[MosaicTrackedSurfaceCount++] = (IOSurfaceRef)CFRetain(surface);
    }
    fprintf(stderr, "[MosaicLayer] IOSurface tracked id=%u size=%zux%zu\n",
            (unsigned)IOSurfaceGetID(surface), width, height);
    fflush(stderr);
}

__attribute__((visibility("default")))
void MosaicRegisterCreatedIOSurface(IOSurfaceRef surface) {
    MosaicTrackCreatedSurface(surface);
}

void MosaicTrackGuestLayer(CALayer* layer) {
    if (layer == nil) {
        return;
    }
    MosaicEnsureMetalCapture();
    MosaicInitializeLayerRegistry();
    MosaicInstallLayerContentsCapture(layer.class);
    @synchronized (MosaicGuestLayersLock) {
        [MosaicGuestLayers addObject:layer];
    }
    id delegate = layer.delegate;
    MosaicInstallHiddenAncestorSelector(delegate);
    SEL windowSelector = sel_registerName("window");
    if (delegate != nil && [delegate respondsToSelector:windowSelector]) {
        id window = ((id (*)(id, SEL))objc_msgSend)(delegate, windowSelector);
        MosaicInstallWindowFlushCapture(window);
    }
    MosaicInstallWindowFlushCapture(NSClassFromString(@"QNSPanel"));
    MosaicInstallWindowFlushCapture(NSClassFromString(@"QNSWindow"));
    id contents = layer.contents;
    if (contents != nil) {
        CFTypeRef value = (__bridge CFTypeRef)contents;
        if (CFGetTypeID(value) == CGImageGetTypeID()) {
            MosaicPublishLayerImage((__bridge CGImageRef)contents);
        } else if (CFGetTypeID(value) == IOSurfaceGetTypeID()) {
            MosaicCaptureIOSurface((IOSurfaceRef)value);
        } else {
            MosaicCaptureCAImageQueue(contents);
        }
    }
    if (!MosaicLayerCaptureLogged) {
        MosaicLayerCaptureLogged = YES;
        fprintf(stderr, "[MosaicLayer] guest layer registered: %s\n",
                NSStringFromClass(layer.class).UTF8String);
        fflush(stderr);
    }
    MosaicRequestGuestLayerDisplay(layer);
    MosaicScheduleGuestDisplayRetries();
}

BOOL MosaicIsGuestLayer(CALayer* layer) {
    if (layer == nil) {
        return NO;
    }
    MosaicInitializeLayerRegistry();
    @synchronized (MosaicGuestLayersLock) {
        return [MosaicGuestLayers containsObject:layer];
    }
}

static NSString* MosaicLayerKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    return key.length > 0 ? key : [NSString stringWithFormat:@"pid-%d", getpid()];
}

static NSString* MosaicLayerFramePath(void) {
    NSURL* groupURL = MosaicRunnerContainerURL();
    if (groupURL == nil) {
        return [NSTemporaryDirectory() stringByAppendingPathComponent:
            [NSString stringWithFormat:@"mosaic-%@-layer.png", MosaicLayerKey()]];
    }
    NSURL* directory = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/frames" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
    return [directory.path stringByAppendingPathComponent:
        [NSString stringWithFormat:@"%@-layer.png", MosaicLayerKey()]];
}

static void MosaicPublishLayerImage(CGImageRef image) {
    if (image == NULL ||
        !atomic_compare_exchange_strong(&MosaicLayerEncodeBusy, &(int){0}, 1)) {
        return;
    }
    CGImageRef retainedImage = CGImageCreateCopy(image);
    if (retainedImage == NULL) {
        atomic_store(&MosaicLayerEncodeBusy, 0);
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSMutableData* png = [NSMutableData data];
        CGImageDestinationRef destination = CGImageDestinationCreateWithData(
            (__bridge CFMutableDataRef)png, CFSTR("public.png"), 1, NULL);
        BOOL encoded = NO;
        if (destination != NULL) {
            CGImageDestinationAddImage(destination, retainedImage, NULL);
            encoded = CGImageDestinationFinalize(destination);
            CFRelease(destination);
        }
        if (encoded) {
            NSString* path = MosaicLayerFramePath();
            if ([png writeToFile:path atomically:YES]) {
                if (!MosaicLayerImageLogged) {
                    MosaicLayerImageLogged = YES;
                    fprintf(stderr, "[MosaicLayer] backing-store frame published: %s (%lux%lu)\n",
                            path.fileSystemRepresentation,
                            (unsigned long)CGImageGetWidth(retainedImage),
                            (unsigned long)CGImageGetHeight(retainedImage));
                    fflush(stderr);
                }
                fprintf(stdout, "__MOSAIC_FRAME__%s\n", path.fileSystemRepresentation);
                fflush(stdout);
            }
        }
        CGImageRelease(retainedImage);
        atomic_store(&MosaicLayerEncodeBusy, 0);
    });
}

static void MosaicLogLayerEvent(const char* event, CALayer* layer) {
    CFTypeRef contents = (__bridge CFTypeRef)layer.contents;
    CFTypeID contentsType = contents != NULL ? CFGetTypeID(contents) : 0;
    CFStringRef contentsTypeDescription = contents != NULL
        ? CFCopyTypeIDDescription(contentsType) : NULL;
    char typeDescription[128] = "none";
    if (contentsTypeDescription != NULL) {
        CFStringGetCString(contentsTypeDescription, typeDescription,
                           sizeof(typeDescription), kCFStringEncodingUTF8);
    }
    fprintf(stderr, "[MosaicLayer] %s class=%s bounds=%.0fx%.0f contents=%s\n",
            event,
            NSStringFromClass(layer.class).UTF8String,
            layer.bounds.size.width,
            layer.bounds.size.height,
            layer.contents != nil ? NSStringFromClass([layer.contents class]).UTF8String : "nil");
    fprintf(stderr, "[MosaicLayer] contents type=%lu cgImage=%lu ioSurface=%lu (%s)\n",
            (unsigned long)contentsType,
            (unsigned long)CGImageGetTypeID(),
            (unsigned long)IOSurfaceGetTypeID(),
            typeDescription);
    fflush(stderr);
    if (contentsTypeDescription != NULL) {
        CFRelease(contentsTypeDescription);
    }
}

static void MosaicReleaseSurfaceBytes(void* info, const void* data, size_t size) {
    (void)info;
    (void)size;
    free((void*)data);
}

static void MosaicCaptureIOSurface(IOSurfaceRef surface) {
    if (surface == NULL || MosaicGuestLayers == nil ||
        atomic_load(&MosaicLayerEncodeBusy) != 0) {
        return;
    }
    size_t width = IOSurfaceGetWidth(surface);
    size_t height = IOSurfaceGetHeight(surface);
    size_t rowBytes = IOSurfaceGetBytesPerRow(surface);
    if (width == 0 || height == 0 || width > 4096 || height > 4096 ||
        rowBytes < width * 4 || rowBytes > width * 8) {
        return;
    }
    size_t byteCount = rowBytes * height;
    uint8_t* bytes = (uint8_t*)malloc(byteCount);
    if (bytes == NULL) {
        return;
    }
    void* baseAddress = IOSurfaceGetBaseAddress(surface);
    if (baseAddress == NULL) {
        free(bytes);
        return;
    }
    if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) != KERN_SUCCESS) {
        free(bytes);
        return;
    }
    memcpy(bytes, baseAddress, byteCount);
    IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
    CGDataProviderRef provider = CGDataProviderCreateWithData(
        NULL, bytes, byteCount, MosaicReleaseSurfaceBytes);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = provider != NULL && colorSpace != NULL
        ? CGImageCreate(width, height, 8, 32, rowBytes, colorSpace,
                        kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little,
                        provider, NULL, false, kCGRenderingIntentDefault)
        : NULL;
    if (image != NULL) {
        if (!MosaicSurfaceCaptureLogged) {
            MosaicSurfaceCaptureLogged = YES;
            fprintf(stderr, "[MosaicLayer] IOSurface backing-store capture active size=%zux%zu\n",
                    width, height);
            fflush(stderr);
        }
        MosaicPublishLayerImage(image);
        CGImageRelease(image);
    }
    if (colorSpace != NULL) CGColorSpaceRelease(colorSpace);
    if (provider != NULL) CGDataProviderRelease(provider);
}

static BOOL MosaicSurfaceHasPixels(IOSurfaceRef surface) {
    if (surface == NULL) {
        return NO;
    }
    size_t width = IOSurfaceGetWidth(surface);
    size_t height = IOSurfaceGetHeight(surface);
    size_t rowBytes = IOSurfaceGetBytesPerRow(surface);
    void* baseAddress = IOSurfaceGetBaseAddress(surface);
    if (width == 0 || height == 0 || rowBytes < width * 4 || baseAddress == NULL ||
        IOSurfaceLock(surface, kIOSurfaceLockReadOnly | kIOSurfaceLockAvoidSync, NULL) !=
            kIOSurfaceSuccess) {
        return NO;
    }
    const uint8_t* bytes = (const uint8_t*)baseAddress;
    size_t nonZeroSamples = 0;
    const size_t stepX = MAX((size_t)1, width / 32);
    const size_t stepY = MAX((size_t)1, height / 32);
    for (size_t y = 0; y < height; y += stepY) {
        const uint8_t* row = bytes + y * rowBytes;
        for (size_t x = 0; x < width; x += stepX) {
            const uint8_t* pixel = row + x * 4;
            if (pixel[0] > 8 || pixel[1] > 8 || pixel[2] > 8 || pixel[3] > 8) {
                ++nonZeroSamples;
            }
        }
    }
    IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly | kIOSurfaceLockAvoidSync, NULL);
    return nonZeroSamples >= 8;
}

static void MosaicCaptureTrackedSurfaceForLayer(CALayer* layer) {
    if (layer == nil || !MosaicIsGuestLayer(layer)) {
        return;
    }
    MosaicInitializeTrackedSurfaces();
    IOSurfaceRef candidates[64];
    size_t candidateCount = 0;
    @synchronized (MosaicTrackedSurfacesLock) {
        candidateCount = MosaicTrackedSurfaceCount;
        for (size_t index = 0; index < candidateCount; ++index) {
            candidates[index] = (IOSurfaceRef)CFRetain(MosaicTrackedSurfaces[index]);
        }
    }
    for (size_t offset = 0; offset < candidateCount; ++offset) {
        IOSurfaceRef surface = candidates[candidateCount - offset - 1];
        if (MosaicSurfaceHasPixels(surface)) {
            if (!MosaicSurfaceCaptureLogged) {
                fprintf(stderr, "[MosaicLayer] tracked Qt surface selected id=%u size=%zux%zu\n",
                        (unsigned)IOSurfaceGetID(surface), IOSurfaceGetWidth(surface),
                        IOSurfaceGetHeight(surface));
                fflush(stderr);
            }
            MosaicCaptureIOSurface(surface);
            for (size_t index = 0; index < candidateCount; ++index) {
                CFRelease(candidates[index]);
            }
            return;
        }
    }
    for (size_t index = 0; index < candidateCount; ++index) {
        CFRelease(candidates[index]);
    }
}

typedef IOSurfaceRef (*MosaicCAImageQueueCopyDisplayedIOSurfaceFunction)(CFTypeRef);
static MosaicCAImageQueueCopyDisplayedIOSurfaceFunction
    MosaicCAImageQueueCopyDisplayedIOSurface;
static BOOL MosaicCAImageQueueSymbolResolved;

static void MosaicCaptureCAImageQueue(id contents) {
    if (contents == nil) {
        return;
    }
    CFTypeRef value = (__bridge CFTypeRef)contents;
    CFStringRef typeDescription = CFCopyTypeIDDescription(CFGetTypeID(value));
    BOOL isImageQueue = typeDescription != NULL &&
        CFStringFind(typeDescription, CFSTR("CAImageQueue"), 0).location != kCFNotFound;
    if (typeDescription != NULL) {
        CFRelease(typeDescription);
    }
    if (!isImageQueue) {
        return;
    }
    if (!MosaicCAImageQueueSymbolResolved) {
        MosaicCAImageQueueSymbolResolved = YES;
        MosaicCAImageQueueCopyDisplayedIOSurface =
            (MosaicCAImageQueueCopyDisplayedIOSurfaceFunction)dlsym(
                RTLD_DEFAULT, "CAImageQueueCopyDisplayedIOSurface");
        if (MosaicCAImageQueueCopyDisplayedIOSurface == NULL) {
            fprintf(stderr, "[MosaicLayer] CAImageQueueCopyDisplayedIOSurface unavailable\n");
            fflush(stderr);
        }
    }
    if (MosaicCAImageQueueCopyDisplayedIOSurface == NULL) {
        return;
    }
    IOSurfaceRef surface = MosaicCAImageQueueCopyDisplayedIOSurface(value);
    if (surface == NULL) {
        return;
    }
    if (!MosaicCAImageQueueCaptureLogged) {
        MosaicCAImageQueueCaptureLogged = YES;
        fprintf(stderr, "[MosaicLayer] CAImageQueue displayed IOSurface capture active\n");
        fflush(stderr);
    }
    MosaicCaptureIOSurface(surface);
    CFRelease(surface);
}

void MosaicCaptureQtBackingStoreFromAppKitCallback(CALayer* layer,
                                                   void* callerFrame,
                                                   void* returnAddress) {
    if (layer == nil || callerFrame == NULL || returnAddress == NULL ||
        !MosaicIsGuestLayer(layer)) {
        return;
    }
    Dl_info callerInfo = {0};
    if (dladdr(returnAddress, &callerInfo) == 0 ||
        callerInfo.dli_fname == NULL ||
        strstr(callerInfo.dli_fname, "libqcocoa") == NULL) {
        return;
    }
    uintptr_t backingStore = ((uintptr_t*)callerFrame)[-1];
    if (backingStore == 0) {
        return;
    }
    uintptr_t buffer = *(uintptr_t*)(backingStore + 0x38);
    if (buffer == 0) {
        return;
    }
    uintptr_t graphicsBuffer = *(uintptr_t*)(buffer + 0x10);
    if (graphicsBuffer == 0) {
        return;
    }
    IOSurfaceRef surface = *(IOSurfaceRef*)(graphicsBuffer + 0x28);
    if (surface == NULL) {
        return;
    }
    if (!MosaicSurfaceCaptureLogged) {
        fprintf(stderr, "[MosaicLayer] Qt flush IOSurface capture active\n");
        fflush(stderr);
    }
    MosaicCaptureIOSurface(surface);
}

static void MosaicSetContents(id layer, SEL selector, id contents) {
    MosaicLayerSetContentsFunction original = MosaicOriginalSetContents;
    Class layerClass = object_getClass(layer);
    for (size_t index = 0; index < MosaicLayerSetContentsHookCount; ++index) {
        if (MosaicLayerSetContentsHooks[index].layerClass == layerClass) {
            original = MosaicLayerSetContentsHooks[index].original;
            break;
        }
    }
    if (original != NULL && original != MosaicSetContents) {
        original(layer, selector, contents);
    }
    if (!MosaicIsGuestLayer((CALayer*)layer) || contents == nil) {
        return;
    }
    CFTypeRef value = (__bridge CFTypeRef)contents;
    if (value != NULL && CFGetTypeID(value) == CGImageGetTypeID()) {
        MosaicPublishLayerImage((CGImageRef)value);
        return;
    }
    if (value != NULL && CFGetTypeID(value) == IOSurfaceGetTypeID()) {
        if (!MosaicSurfaceCaptureLogged) {
            fprintf(stderr, "[MosaicLayer] CALayer IOSurface input received id=%u\n",
                    (unsigned)IOSurfaceGetID((IOSurfaceRef)value));
            fflush(stderr);
        }
        MosaicCaptureIOSurface((IOSurfaceRef)value);
        return;
    }
    MosaicCaptureCAImageQueue(contents);
    if (!MosaicLayerNoImageLogged) {
        MosaicLayerNoImageLogged = YES;
        fprintf(stderr, "[MosaicLayer] guest layer contents are not a CGImage (%s)\n",
                NSStringFromClass([contents class]).UTF8String);
        fflush(stderr);
    }
}

typedef void (*MosaicLayerAddSublayerFunction)(id, SEL, CALayer*);
static MosaicLayerAddSublayerFunction MosaicOriginalAddSublayer;

static void MosaicAddSublayer(id layer, SEL selector, CALayer* child) {
    MosaicOriginalAddSublayer(layer, selector, child);
    if (MosaicIsGuestLayer((CALayer*)layer)) {
        MosaicTrackGuestLayer(child);
    }
}

typedef void (*MosaicLayerVoidFunction)(id, SEL);
static MosaicLayerVoidFunction MosaicOriginalDisplay;
static MosaicLayerVoidFunction MosaicOriginalSetNeedsDisplay;

typedef void (*MosaicWindowSetVisibleFunction)(id, SEL, BOOL);
typedef void (*MosaicWindowOrderFunction)(id, SEL);
typedef void (*MosaicWindowOrderSenderFunction)(id, SEL, id);
typedef struct {
    Class windowClass;
    MosaicWindowSetVisibleFunction setVisible;
    MosaicWindowOrderFunction orderFrontRegardless;
    MosaicWindowOrderSenderFunction makeKeyAndOrderFront;
    MosaicWindowOrderSenderFunction orderFront;
} MosaicWindowPresentationHook;
static MosaicWindowPresentationHook MosaicWindowPresentationHooks[8];
static size_t MosaicWindowPresentationHookCount;

static MosaicWindowPresentationHook* MosaicWindowPresentationHookForClass(Class cls) {
    for (size_t index = 0; index < MosaicWindowPresentationHookCount; ++index) {
        if (MosaicWindowPresentationHooks[index].windowClass == cls) {
            return &MosaicWindowPresentationHooks[index];
        }
    }
    return NULL;
}

static void MosaicWindowSetVisible(id window, SEL selector, BOOL visible) {
    Class cls = object_getClass(window);
    MosaicWindowPresentationHook* hook = MosaicWindowPresentationHookForClass(cls);
    if (hook != NULL && hook->setVisible != NULL) {
        hook->setVisible(window, selector, visible);
    }
    if (visible) {
        MosaicRequestAllGuestLayerDisplays();
    }
}

static void MosaicWindowOrderFrontRegardless(id window, SEL selector) {
    Class cls = object_getClass(window);
    MosaicWindowPresentationHook* hook = MosaicWindowPresentationHookForClass(cls);
    if (hook != NULL && hook->orderFrontRegardless != NULL) {
        hook->orderFrontRegardless(window, selector);
    }
    MosaicRequestAllGuestLayerDisplays();
}

static void MosaicWindowMakeKeyAndOrderFront(id window, SEL selector, id sender) {
    Class cls = object_getClass(window);
    MosaicWindowPresentationHook* hook = MosaicWindowPresentationHookForClass(cls);
    if (hook != NULL && hook->makeKeyAndOrderFront != NULL) {
        hook->makeKeyAndOrderFront(window, selector, sender);
    }
    MosaicRequestAllGuestLayerDisplays();
}

static void MosaicWindowOrderFront(id window, SEL selector, id sender) {
    Class cls = object_getClass(window);
    MosaicWindowPresentationHook* hook = MosaicWindowPresentationHookForClass(cls);
    if (hook != NULL && hook->orderFront != NULL) {
        hook->orderFront(window, selector, sender);
    }
    MosaicRequestAllGuestLayerDisplays();
}

static void MosaicDisplay(id layer, SEL selector) {
    MosaicOriginalDisplay(layer, selector);
    CALayer* guestLayer = (CALayer*)layer;
    if (!MosaicIsGuestLayer(guestLayer)) {
        return;
    }
    if (!MosaicLayerDisplayLogged) {
        MosaicLayerDisplayLogged = YES;
        MosaicLogLayerEvent("display", guestLayer);
    }
    MosaicCaptureTrackedSurfaceForLayer(guestLayer);
}

static void MosaicSetNeedsDisplay(id layer, SEL selector) {
    MosaicOriginalSetNeedsDisplay(layer, selector);
    CALayer* guestLayer = (CALayer*)layer;
    if (MosaicIsGuestLayer(guestLayer) && !MosaicLayerNeedsDisplayLogged) {
        MosaicLayerNeedsDisplayLogged = YES;
        MosaicLogLayerEvent("setNeedsDisplay", guestLayer);
    }
    if (MosaicIsGuestLayer(guestLayer)) {
        MosaicCaptureCAImageQueue(guestLayer.contents);
        MosaicCaptureTrackedSurfaceForLayer(guestLayer);
        MosaicRequestGuestLayerDisplay(guestLayer);
    }
}

static void MosaicSetViewsNeedDisplay(id window, SEL selector, BOOL needsDisplay) {
    (void)selector;
    if (atomic_fetch_add(&MosaicSetViewsNeedDisplayHits, 1) == 0) {
        fprintf(stderr, "[MosaicLayer] setViewsNeedDisplay hit class=%s needs=%d\n",
                object_getClass(window) != Nil
                    ? class_getName(object_getClass(window)) : "<nil>",
                needsDisplay);
        fflush(stderr);
    }
    if (!needsDisplay || window == nil ||
        ![window respondsToSelector:@selector(contentView)]) {
        return;
    }
    id contentView = ((id (*)(id, SEL))objc_msgSend)(window,
                                                     @selector(contentView));
    if (contentView == nil ||
        ![contentView respondsToSelector:@selector(layer)]) {
        return;
    }
    id layer = ((id (*)(id, SEL))objc_msgSend)(contentView, @selector(layer));
    if (atomic_fetch_add(&MosaicQtCallbackDiagnostics, 1) == 0) {
        fprintf(stderr, "[MosaicLayer] setViewsNeedDisplay contentView=%s layer=%s ptr=%p\n",
                object_getClass(contentView) != Nil
                    ? class_getName(object_getClass(contentView)) : "<nil>",
                object_getClass(layer) != Nil
                    ? class_getName(object_getClass(layer)) : "<nil>",
                layer);
        fflush(stderr);
    }
    if (![layer isKindOfClass:CALayer.class]) {
        return;
    }
    MosaicCaptureQtBackingStoreFromAppKitCallback(
        (CALayer*)layer,
        __builtin_frame_address(1),
        __builtin_return_address(0));
    if ([contentView respondsToSelector:@selector(setNeedsDisplay:)]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(contentView,
                                                 @selector(setNeedsDisplay:),
                                                 YES);
    }
}

static id MosaicWindowScreen(id window, SEL selector) {
    (void)window;
    (void)selector;
    Class screenClass = NSClassFromString(@"NSScreen");
    SEL mainScreenSelector = sel_registerName("mainScreen");
    return screenClass != Nil && [screenClass respondsToSelector:mainScreenSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(screenClass, mainScreenSelector)
        : nil;
}

static char MosaicWindowDelegateAssociationKey;

static void MosaicWindowSetDelegate(id window, SEL selector, id delegate) {
    (void)selector;
    if (window != nil) {
        objc_setAssociatedObject(window,
                                 &MosaicWindowDelegateAssociationKey,
                                 delegate,
                                 OBJC_ASSOCIATION_ASSIGN);
    }
}

static id MosaicWindowDelegate(id window, SEL selector) {
    (void)selector;
    return window != nil
        ? objc_getAssociatedObject(window, &MosaicWindowDelegateAssociationKey)
        : nil;
}

static void MosaicWindowSetBoolProperty(id window, SEL selector, BOOL value) {
    (void)window;
    (void)selector;
    (void)value;
}

static BOOL MosaicWindowBoolProperty(id window, SEL selector) {
    (void)window;
    (void)selector;
    return NO;
}

static void MosaicWindowSetIntegerProperty(id window, SEL selector, NSInteger value) {
    (void)window;
    (void)selector;
    (void)value;
}

static void MosaicWindowSetUnsignedProperty(id window, SEL selector, NSUInteger value) {
    (void)window;
    (void)selector;
    (void)value;
}

static NSUInteger MosaicWindowUnsignedProperty(id window, SEL selector) {
    (void)window;
    (void)selector;
    return 0;
}

static void MosaicInstallWindowFlushCapture(id window) {
    if (window == nil) {
        return;
    }
    Class windowClass = object_isClass(window) ? (Class)window : object_getClass(window);
    if (windowClass == Nil) {
        return;
    }
    // Qt's QCocoaWindow queries the native panel's screen during geometry
    // recreation. The iOS bridge has one synthetic NSScreen, so expose that
    // identity on private QNSPanel/QNSWindow classes when they are registered.
    class_addMethod(windowClass,
                    sel_registerName("screen"),
                    (IMP)MosaicWindowScreen,
                    "@@:");
    class_addMethod(windowClass,
                    sel_registerName("setDelegate:"),
                    (IMP)MosaicWindowSetDelegate,
                    "v@:@");
    class_addMethod(windowClass,
                    sel_registerName("delegate"),
                    (IMP)MosaicWindowDelegate,
                    "@@:");
    // These persistence/appearance toggles are part of AppKit's NSWindow
    // contract and are touched by Qt's QNSPanel setup. They have no UIKit
    // equivalent, but accepting them keeps the guest window lifecycle alive.
    const SEL boolSetters[] = {
        sel_registerName("setRestorable:"),
        sel_registerName("setReleasedWhenClosed:"),
        sel_registerName("setHidesOnDeactivate:"),
        sel_registerName("setFloatingPanel:"),
        sel_registerName("setBecomesKeyOnlyIfNeeded:"),
        sel_registerName("setHasShadow:"),
        sel_registerName("setOpaque:"),
        sel_registerName("setMovable:"),
        sel_registerName("setMovableByWindowBackground:"),
    };
    for (NSUInteger index = 0; index < sizeof(boolSetters) / sizeof(boolSetters[0]); ++index) {
        class_addMethod(windowClass, boolSetters[index], (IMP)MosaicWindowSetBoolProperty, "v@:c");
    }
    const SEL boolGetters[] = {
        sel_registerName("isRestorable"),
        sel_registerName("isReleasedWhenClosed"),
        sel_registerName("hidesOnDeactivate"),
        sel_registerName("isFloatingPanel"),
        sel_registerName("becomesKeyOnlyIfNeeded"),
        sel_registerName("hasShadow"),
        sel_registerName("isOpaque"),
        sel_registerName("isMovable"),
        sel_registerName("isMovableByWindowBackground"),
    };
    for (NSUInteger index = 0; index < sizeof(boolGetters) / sizeof(boolGetters[0]); ++index) {
        class_addMethod(windowClass, boolGetters[index], (IMP)MosaicWindowBoolProperty, "c@:");
    }
    class_addMethod(windowClass,
                    sel_registerName("setLevel:"),
                    (IMP)MosaicWindowSetIntegerProperty,
                    "v@:q");
    class_addMethod(windowClass,
                    sel_registerName("setStyleMask:"),
                    (IMP)MosaicWindowSetUnsignedProperty,
                    "v@:Q");
    class_addMethod(windowClass,
                    sel_registerName("styleMask"),
                    (IMP)MosaicWindowUnsignedProperty,
                    "Q@:");
    class_addMethod(windowClass,
                    sel_registerName("setCollectionBehavior:"),
                    (IMP)MosaicWindowSetUnsignedProperty,
                    "v@:Q");
    class_addMethod(windowClass,
                    sel_registerName("collectionBehavior"),
                    (IMP)MosaicWindowUnsignedProperty,
                    "Q@:");
    class_addMethod(windowClass,
                    sel_registerName("setTabbingMode:"),
                    (IMP)MosaicWindowSetIntegerProperty,
                    "v@:q");
    class_addMethod(windowClass,
                    sel_registerName("setTabbingIdentifier:"),
                    (IMP)MosaicWindowSetDelegate,
                    "v@:@");
    MosaicWindowPresentationHook* presentationHook =
        MosaicWindowPresentationHookForClass(windowClass);
    if (presentationHook == NULL && MosaicWindowPresentationHookCount < 8) {
        presentationHook = &MosaicWindowPresentationHooks[MosaicWindowPresentationHookCount++];
        *presentationHook = (MosaicWindowPresentationHook){.windowClass = windowClass};
        Method method = class_getInstanceMethod(windowClass, @selector(setVisible:));
        presentationHook->setVisible = method != NULL
            ? (MosaicWindowSetVisibleFunction)method_getImplementation(method) : NULL;
        class_replaceMethod(windowClass, @selector(setVisible:),
                            (IMP)MosaicWindowSetVisible, "v@:c");
        method = class_getInstanceMethod(windowClass, @selector(orderFrontRegardless));
        presentationHook->orderFrontRegardless = method != NULL
            ? (MosaicWindowOrderFunction)method_getImplementation(method) : NULL;
        class_replaceMethod(windowClass, @selector(orderFrontRegardless),
                            (IMP)MosaicWindowOrderFrontRegardless, "v@:");
        method = class_getInstanceMethod(windowClass, @selector(makeKeyAndOrderFront:));
        presentationHook->makeKeyAndOrderFront = method != NULL
            ? (MosaicWindowOrderSenderFunction)method_getImplementation(method) : NULL;
        class_replaceMethod(windowClass, @selector(makeKeyAndOrderFront:),
                            (IMP)MosaicWindowMakeKeyAndOrderFront, "v@:@");
        method = class_getInstanceMethod(windowClass, @selector(orderFront:));
        presentationHook->orderFront = method != NULL
            ? (MosaicWindowOrderSenderFunction)method_getImplementation(method) : NULL;
        class_replaceMethod(windowClass, @selector(orderFront:),
                            (IMP)MosaicWindowOrderFront, "v@:@");
    }
    SEL selector = @selector(setViewsNeedDisplay:);
    Method existing = class_getInstanceMethod(windowClass, selector);
    IMP previous = existing != NULL ? method_getImplementation(existing) : NULL;
    class_replaceMethod(windowClass, selector, (IMP)MosaicSetViewsNeedDisplay, "v@:c");
    static NSMutableSet<NSString*>* loggedClasses;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        loggedClasses = [NSMutableSet set];
    });
    NSString* className = NSStringFromClass(windowClass);
    @synchronized (loggedClasses) {
        if (![loggedClasses containsObject:className]) {
            [loggedClasses addObject:className];
            fprintf(stderr, "[MosaicLayer] setViewsNeedDisplay installed class=%s previous=%p\n",
                    className.UTF8String, previous);
            fflush(stderr);
        }
    }
}

static void MosaicInstallLayerCapture(void) {
    MosaicInitializeLayerRegistry();
    Method contentsMethod = class_getInstanceMethod(CALayer.class, @selector(setContents:));
    Method sublayerMethod = class_getInstanceMethod(CALayer.class, @selector(addSublayer:));
    Method displayMethod = class_getInstanceMethod(CALayer.class, @selector(display));
    Method needsDisplayMethod = class_getInstanceMethod(CALayer.class, @selector(setNeedsDisplay));
    if (contentsMethod != NULL) {
        MosaicOriginalSetContents = (MosaicLayerSetContentsFunction)
            method_getImplementation(contentsMethod);
        method_setImplementation(contentsMethod, (IMP)MosaicSetContents);
    }
    if (sublayerMethod != NULL) {
        MosaicOriginalAddSublayer = (MosaicLayerAddSublayerFunction)
            method_getImplementation(sublayerMethod);
        method_setImplementation(sublayerMethod, (IMP)MosaicAddSublayer);
    }
    if (displayMethod != NULL) {
        MosaicOriginalDisplay = (MosaicLayerVoidFunction)method_getImplementation(displayMethod);
        method_setImplementation(displayMethod, (IMP)MosaicDisplay);
    }
    if (needsDisplayMethod != NULL) {
        MosaicOriginalSetNeedsDisplay =
            (MosaicLayerVoidFunction)method_getImplementation(needsDisplayMethod);
        method_setImplementation(needsDisplayMethod, (IMP)MosaicSetNeedsDisplay);
    }
    class_replaceMethod(NSObject.class,
                        @selector(setViewsNeedDisplay:),
                        (IMP)MosaicSetViewsNeedDisplay,
                        "v@:c");
    // QNSView is a private Qt class that is created after this constructor
    // runs, so looking it up once above is racy. Install the harmless
    // focus-ring setter on NSObject as a fallback; concrete Qt classes inherit
    // it automatically while retaining any more specific implementation.
    class_addMethod(NSObject.class,
                    sel_registerName("setFocusRingType:"),
                    (IMP)MosaicSetFocusRingType,
                    "v@:q");
    MosaicInstallFocusRingSelectorForClass(NSClassFromString(@"QNSView"));
}

__attribute__((constructor))
static void MosaicAppKitLayerInitialize(void) {
    MosaicInstallLayerCapture();
}
