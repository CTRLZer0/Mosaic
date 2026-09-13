/*
 * Mosaic — isolated runner process support.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: runner telemetry plus native Apple guest window/input adapters.
 * Native UIKit top-levels publish through Mosaic's proven per-window surface
 * backend (the same host compositor contract used by MosaicQtQPA/FreeCAD), not
 * through the legacy single-frame guest surface path.
 *
 * Changelog:
 * - 2026-08-31: make the shared display link a real input fallback when Darwin notify is unavailable.
 * - 2026-08-31: defer native window-backend startup until generation transport environment is installed.
 * - 2026-08-31: route each native UIWindow through the shared per-window compositor contract.
 * - 2026-08-31: preserve native window identity, geometry, visibility and z-order across frames.
 * - 2026-08-31: hit-test Input Ring v3 screen-space events against the native top-level stack.
 * - 2026-08-31: keep failed text sidecars from leaking transport tokens to UIKit.
 * - 2026-08-31: harden native input traversal with no-follow directory FDs.
 * - 2026-08-31: use Input Ring v3 Darwin doorbells for event-driven UIKit input.
 * - 2026-08-31: expose native guest main-bundle context for iOS/iPadOS execution.
 * - 2026-08-30: initial process CPU telemetry for the per-app performance HUD.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOSurface/IOSurfaceRef.h>
#import <IOKit/IOReturn.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>

#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <notify.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../../src/core/include/mosaic/core/InputRing.h"
#include "../../../src/core/include/mosaic/core/WindowSurfaceProtocol.h"

static const NSUInteger kMosaicNativeInputDrainLimit = 256;
static const NSUInteger kMosaicNativeTextSidecarMaximumBytes = 1024 * 1024;
static const CGFloat kMosaicNativeMaximumSurfaceDimension = 4096.0;
static const NSInteger kMosaicNativePresentationFPS = 30;
static NSString* const kMosaicFastInputNotifyPrefix = @"dev.mosaic.fastinput.";

@interface MosaicRunnerNativeWindowState : NSObject {
@public
    IOSurfaceRef _surfaces[2];
}
@property(nonatomic, weak, nullable) UIWindow* window;
@property(nonatomic, assign) uint64_t windowID;
@property(nonatomic, assign) size_t surfaceWidth;
@property(nonatomic, assign) size_t surfaceHeight;
@property(nonatomic, assign) NSUInteger nextSurface;
@property(nonatomic, assign) NSInteger order;
@property(nonatomic, assign) BOOL announced;
@property(nonatomic, assign) BOOL lastVisible;
@property(nonatomic, assign) CGRect lastFrame;
@property(nonatomic, assign) CGSize lastScreenSize;
@end

@implementation MosaicRunnerNativeWindowState
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _surfaces[0] = NULL;
        _surfaces[1] = NULL;
    }
    return self;
}
- (void)dealloc {
    for (NSUInteger index = 0; index < 2; ++index) {
        if (_surfaces[index] != NULL) {
            CFRelease(_surfaces[index]);
            _surfaces[index] = NULL;
        }
    }
}
@end

@interface MosaicRunnerNativeDisplayLinkTarget : NSObject
- (void)displayLinkFired:(CADisplayLink*)displayLink;
@end

static dispatch_source_t gMosaicPerformanceTimer;
static double gMosaicPreviousCPUSeconds = NAN;
static double gMosaicPreviousWallSeconds = NAN;
static NSBundle* gMosaicGuestMainBundle;

static NSMutableDictionary<NSNumber*, MosaicRunnerNativeWindowState*>* gMosaicNativeWindows;
static NSInteger gMosaicNativeNextWindowOrder;
static UIWindow* gMosaicNativeKeyWindow;
static UIWindow* gMosaicNativePointerWindow;
static UIView* gMosaicPressedView;
static CGPoint gMosaicLastPointerPoint;
static id gMosaicWindowVisibleObserver;
static id gMosaicWindowKeyObserver;
static id gMosaicWindowHiddenObserver;
static CADisplayLink* gMosaicNativeDisplayLink;
static MosaicRunnerNativeDisplayLinkTarget* gMosaicNativeDisplayLinkTarget;
static BOOL gMosaicNativeWindowBackendLogged;

static int gMosaicNativeInputFD = -1;
static MosaicInputRing* gMosaicNativeInputRing;
static size_t gMosaicNativeInputRingLength;
static NSString* gMosaicNativeInputKey;
static int gMosaicNativeInputNotifyToken = -1;

static void MosaicRunnerDrainNativeInput(void);

static BOOL MosaicRunnerIsNativeMobileGuest(void) {
    const char* kind = getenv("MOSAIC_GUEST_KIND");
    return kind != NULL && strcmp(kind, "uikit") == 0;
}

static BOOL MosaicRunnerSafeName(NSString* value) {
    if (value.length == 0) return NO;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    return [value rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

static NSString* MosaicRunnerSafeInputKey(void) {
    const char* raw = getenv("MOSAIC_GUEST_FRAME_KEY");
    if (raw == NULL || raw[0] == '\0') return nil;
    NSString* key = [NSString stringWithUTF8String:raw];
    return MosaicRunnerSafeName(key) ? key : nil;
}

static NSString* MosaicRunnerAppGroupIdentifier(void) {
    const char* raw = getenv("MOSAIC_RUNNER_APP_GROUP");
    if (raw == NULL || raw[0] == '\0') return nil;
    NSString* group = [NSString stringWithUTF8String:raw];
    return group.length > 0 ? group : nil;
}

static int MosaicRunnerOpenOrCreateDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    (void)mkdirat(parentFD, name, 0700);
    return openat(parentFD, name,
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

static int MosaicRunnerOpenTransportDirectory(NSString* appGroupIdentifier,
                                              const char* transportDirectory) {
    if (appGroupIdentifier.length == 0 || transportDirectory == NULL) return -1;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) return -1;

    int groupFD = open(groupURL.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return -1;
    int runnerFD = MosaicRunnerOpenOrCreateDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return -1;
    int transportFD = MosaicRunnerOpenOrCreateDirectoryAt(runnerFD, transportDirectory);
    close(runnerFD);
    return transportFD;
}

static NSBundle* MosaicRunnerGuestMainBundle(id self, SEL command) {
    (void)self;
    (void)command;
    return gMosaicGuestMainBundle;
}

#pragma mark - Shared window backend producer

static uint64_t MosaicRunnerWindowID(UIWindow* window) {
    return window != nil ? (uint64_t)(uintptr_t)(__bridge void*)window : 0;
}

static MosaicRunnerNativeWindowState* MosaicRunnerStateForWindow(UIWindow* window, BOOL create) {
    if (window == nil) return nil;
    if (gMosaicNativeWindows == nil) {
        if (!create) return nil;
        gMosaicNativeWindows = [NSMutableDictionary dictionary];
    }
    uint64_t windowID = MosaicRunnerWindowID(window);
    NSNumber* key = @(windowID);
    MosaicRunnerNativeWindowState* state = gMosaicNativeWindows[key];
    if (state == nil && create) {
        state = [[MosaicRunnerNativeWindowState alloc] init];
        state.window = window;
        state.windowID = windowID;
        state.order = ++gMosaicNativeNextWindowOrder;
        gMosaicNativeWindows[key] = state;
    } else if (state != nil) {
        state.window = window;
    }
    return state;
}

static CGSize MosaicRunnerScreenSize(UIWindow* window) {
    CGSize size = window.screen.bounds.size;
    if (size.width <= 0.0 || size.height <= 0.0) size = window.bounds.size;
    return CGSizeMake(MAX(1.0, size.width), MAX(1.0, size.height));
}

static CGRect MosaicRunnerWindowFrame(UIWindow* window) {
    CGRect frame = window.frame;
    if (CGRectIsNull(frame) || CGRectIsInfinite(frame) ||
        frame.size.width <= 0.0 || frame.size.height <= 0.0) {
        frame = CGRectMake(0.0, 0.0,
                           MAX(1.0, window.bounds.size.width),
                           MAX(1.0, window.bounds.size.height));
    }
    return frame;
}

static NSInteger MosaicRunnerWindowZOrder(MosaicRunnerNativeWindowState* state) {
    UIWindow* window = state.window;
    if (window == nil) return state.order;
    double level = MIN(MAX((double)window.windowLevel, -10000.0), 10000.0);
    long long levelBucket = llround(level * 1000.0);
    return (NSInteger)(levelBucket * 1000000LL + (long long)state.order);
}

static BOOL MosaicRunnerWindowVisible(UIWindow* window) {
    return window != nil && !window.hidden && window.alpha > 0.0 &&
           window.bounds.size.width > 0.0 && window.bounds.size.height > 0.0;
}

static void MosaicRunnerReleaseWindowSurfaces(MosaicRunnerNativeWindowState* state) {
    if (state == nil) return;
    for (NSUInteger index = 0; index < 2; ++index) {
        if (state->_surfaces[index] != NULL) {
            CFRelease(state->_surfaces[index]);
            state->_surfaces[index] = NULL;
        }
    }
    state.surfaceWidth = 0;
    state.surfaceHeight = 0;
    state.nextSurface = 0;
}

static IOSurfaceRef MosaicRunnerCreateWindowSurface(size_t width, size_t height) {
    if (width == 0 || height == 0 || width > SIZE_MAX / 4 ||
        height > SIZE_MAX / (width * 4)) return NULL;
    const size_t bytesPerRow = width * 4;
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @(width),
        (__bridge NSString*)kIOSurfaceHeight: @(height),
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @(bytesPerRow),
        (__bridge NSString*)kIOSurfaceAllocSize: @(bytesPerRow * height),
        (__bridge NSString*)kIOSurfacePixelFormat: @((uint32_t)0x42475241),
        (__bridge NSString*)kIOSurfaceIsGlobal: @YES,
    };
    return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

static BOOL MosaicRunnerPrepareWindowSurfaces(MosaicRunnerNativeWindowState* state,
                                              size_t width,
                                              size_t height) {
    if (state == nil || width == 0 || height == 0) return NO;
    if (state.surfaceWidth == width && state.surfaceHeight == height &&
        state->_surfaces[0] != NULL && state->_surfaces[1] != NULL) return YES;

    MosaicRunnerReleaseWindowSurfaces(state);
    state->_surfaces[0] = MosaicRunnerCreateWindowSurface(width, height);
    state->_surfaces[1] = MosaicRunnerCreateWindowSurface(width, height);
    if (state->_surfaces[0] == NULL || state->_surfaces[1] == NULL) {
        MosaicRunnerReleaseWindowSurfaces(state);
        return NO;
    }
    state.surfaceWidth = width;
    state.surfaceHeight = height;
    return YES;
}

static void MosaicRunnerAnnounceWindow(MosaicRunnerNativeWindowState* state,
                                       IOSurfaceID surfaceID,
                                       size_t surfaceWidth,
                                       size_t surfaceHeight,
                                       BOOL visible,
                                       BOOL alive) {
    if (state == nil || state.windowID == 0) return;
    NSString* inputKey = MosaicRunnerSafeInputKey();
    if (inputKey.length == 0) return;

    UIWindow* window = state.window;
    CGRect frame = window != nil ? MosaicRunnerWindowFrame(window) : state.lastFrame;
    CGSize screen = window != nil ? MosaicRunnerScreenSize(window) : state.lastScreenSize;
    if (screen.width <= 0.0 || screen.height <= 0.0) return;
    state.lastFrame = frame;
    state.lastScreenSize = screen;

    fprintf(stdout,
        MOSAIC_WINDOW_SURFACE_MARKER "%u,%zu,%zu,%s,%llu,%lld,%lld,%lld,%lld,%lld,%d,%d,%lld,%lld\n",
        (unsigned int)surfaceID,
        surfaceWidth,
        surfaceHeight,
        inputKey.UTF8String,
        (unsigned long long)state.windowID,
        (long long)llround(CGRectGetMinX(frame)),
        (long long)llround(CGRectGetMinY(frame)),
        (long long)MAX(1LL, llround(CGRectGetWidth(frame))),
        (long long)MAX(1LL, llround(CGRectGetHeight(frame))),
        (long long)MosaicRunnerWindowZOrder(state),
        visible ? 1 : 0,
        alive ? 1 : 0,
        (long long)MAX(1LL, llround(screen.width)),
        (long long)MAX(1LL, llround(screen.height)));
    fflush(stdout);
}

static void MosaicRunnerPublishWindow(MosaicRunnerNativeWindowState* state) {
    UIWindow* window = state.window;
    if (window == nil) {
        if (state.announced) MosaicRunnerAnnounceWindow(state, 0, 0, 0, NO, NO);
        return;
    }

    const BOOL visible = MosaicRunnerWindowVisible(window);
    state.lastFrame = MosaicRunnerWindowFrame(window);
    state.lastScreenSize = MosaicRunnerScreenSize(window);
    if (!visible) {
        if (state.announced && state.lastVisible) {
            MosaicRunnerAnnounceWindow(state, 0, 0, 0, NO, YES);
        }
        state.lastVisible = NO;
        return;
    }

    CGSize points = window.bounds.size;
    CGFloat scale = window.screen.scale > 0.0 ? window.screen.scale : 1.0;
    scale = MIN(MAX(scale, 1.0), 2.0);
    const CGFloat largest = MAX(points.width * scale, points.height * scale);
    if (largest > kMosaicNativeMaximumSurfaceDimension) {
        scale *= kMosaicNativeMaximumSurfaceDimension / largest;
    }
    const size_t width = (size_t)MAX(1.0, floor(points.width * scale));
    const size_t height = (size_t)MAX(1.0, floor(points.height * scale));
    if (!MosaicRunnerPrepareWindowSurfaces(state, width, height)) return;

    IOSurfaceRef surface = state->_surfaces[state.nextSurface];
    state.nextSurface = (state.nextSurface + 1u) % 2u;
    if (surface == NULL || IOSurfaceLock(surface, 0, NULL) != kIOReturnSuccess) return;
    void* base = IOSurfaceGetBaseAddress(surface);
    const size_t bytesPerRow = IOSurfaceGetBytesPerRow(surface);
    if (base == NULL || bytesPerRow < width * 4) {
        IOSurfaceUnlock(surface, 0, NULL);
        return;
    }

    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = colorSpace != NULL
        ? CGBitmapContextCreate(base, width, height, 8, bytesPerRow, colorSpace,
                               kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst)
        : NULL;
    if (colorSpace != NULL) CGColorSpaceRelease(colorSpace);
    if (context == NULL) {
        IOSurfaceUnlock(surface, 0, NULL);
        return;
    }

    CGContextClearRect(context, CGRectMake(0, 0, width, height));
    CGContextTranslateCTM(context, 0.0, (CGFloat)height);
    CGContextScaleCTM(context, scale, -scale);
    [window.layer renderInContext:context];
    CGContextFlush(context);
    CGContextRelease(context);
    IOSurfaceUnlock(surface, 0, NULL);

    state.announced = YES;
    state.lastVisible = YES;
    MosaicRunnerAnnounceWindow(state, IOSurfaceGetID(surface), width, height, YES, YES);

    if (!gMosaicNativeWindowBackendLogged) {
        gMosaicNativeWindowBackendLogged = YES;
        fprintf(stderr,
            "[MosaicUIKit] shared window backend active protocol=%u firstWindow=%llu\n",
            MOSAIC_WINDOW_SURFACE_PROTOCOL_VERSION,
            (unsigned long long)state.windowID);
        fflush(stderr);
    }
}

static NSArray<MosaicRunnerNativeWindowState*>* MosaicRunnerWindowStatesInZOrder(BOOL frontToBack) {
    NSArray<MosaicRunnerNativeWindowState*>* states = gMosaicNativeWindows.allValues ?: @[];
    return [states sortedArrayUsingComparator:^NSComparisonResult(
        MosaicRunnerNativeWindowState* left, MosaicRunnerNativeWindowState* right) {
        NSInteger lz = MosaicRunnerWindowZOrder(left);
        NSInteger rz = MosaicRunnerWindowZOrder(right);
        if (lz == rz) return NSOrderedSame;
        if (frontToBack) return lz > rz ? NSOrderedAscending : NSOrderedDescending;
        return lz < rz ? NSOrderedAscending : NSOrderedDescending;
    }];
}

static void MosaicRunnerPublishNativeWindows(void) {
    if (!MosaicRunnerIsNativeMobileGuest() || gMosaicNativeWindows.count == 0) return;
    NSArray<NSNumber*>* keys = [gMosaicNativeWindows.allKeys copy];
    for (NSNumber* key in keys) {
        MosaicRunnerNativeWindowState* state = gMosaicNativeWindows[key];
        if (state.window == nil) {
            if (state.announced) MosaicRunnerAnnounceWindow(state, 0, 0, 0, NO, NO);
            [gMosaicNativeWindows removeObjectForKey:key];
            continue;
        }
        MosaicRunnerPublishWindow(state);
    }
}

static void MosaicRunnerEnsureDisplayLink(void) {
    if (gMosaicNativeDisplayLink != nil || !MosaicRunnerIsNativeMobileGuest()) return;
    if (gMosaicNativeDisplayLinkTarget == nil) {
        gMosaicNativeDisplayLinkTarget = [[MosaicRunnerNativeDisplayLinkTarget alloc] init];
    }
    CADisplayLink* displayLink = [CADisplayLink displayLinkWithTarget:gMosaicNativeDisplayLinkTarget
                                                             selector:@selector(displayLinkFired:)];
    displayLink.preferredFramesPerSecond = kMosaicNativePresentationFPS;
    [displayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    gMosaicNativeDisplayLink = displayLink;
}

static void MosaicRunnerRememberGuestWindow(NSNotification* notification, BOOL promote) {
    UIWindow* window = [notification.object isKindOfClass:UIWindow.class]
        ? (UIWindow*)notification.object : nil;
    if (window == nil) return;
    MosaicRunnerNativeWindowState* state = MosaicRunnerStateForWindow(window, YES);
    if (state == nil) return;
    if (promote) state.order = ++gMosaicNativeNextWindowOrder;
    if ([notification.name isEqualToString:UIWindowDidBecomeKeyNotification]) {
        gMosaicNativeKeyWindow = window;
    }
    MosaicRunnerEnsureDisplayLink();
}

static void MosaicRunnerHideGuestWindow(NSNotification* notification) {
    UIWindow* window = [notification.object isKindOfClass:UIWindow.class]
        ? (UIWindow*)notification.object : nil;
    MosaicRunnerNativeWindowState* state = MosaicRunnerStateForWindow(window, NO);
    if (state == nil) return;
    if (state.announced) MosaicRunnerAnnounceWindow(state, 0, 0, 0, NO, YES);
    state.lastVisible = NO;
    if (gMosaicNativeKeyWindow == window) gMosaicNativeKeyWindow = nil;
    if (gMosaicNativePointerWindow == window) gMosaicNativePointerWindow = nil;
}

@implementation MosaicRunnerNativeDisplayLinkTarget
- (void)displayLinkFired:(CADisplayLink*)displayLink {
    (void)displayLink;
    MosaicRunnerPublishNativeWindows();
    if (gMosaicNativeInputNotifyToken < 0) MosaicRunnerDrainNativeInput();
}
@end

#pragma mark - Native input adapter

static UIView* MosaicRunnerFindFirstResponder(UIView* root) {
    if (root == nil) return nil;
    if (root.isFirstResponder) return root;
    for (UIView* child in root.subviews) {
        UIView* responder = MosaicRunnerFindFirstResponder(child);
        if (responder != nil) return responder;
    }
    return nil;
}

static UIScrollView* MosaicRunnerScrollViewForView(UIView* view) {
    for (UIView* current = view; current != nil; current = current.superview) {
        if ([current isKindOfClass:UIScrollView.class]) return (UIScrollView*)current;
    }
    return nil;
}

static UIControl* MosaicRunnerControlForView(UIView* view) {
    for (UIView* current = view; current != nil; current = current.superview) {
        if ([current isKindOfClass:UIControl.class]) return (UIControl*)current;
    }
    return nil;
}

static UIWindow* MosaicRunnerFrontWindowAtPoint(CGPoint screenPoint) {
    if (gMosaicNativePointerWindow != nil && MosaicRunnerWindowVisible(gMosaicNativePointerWindow)) {
        return gMosaicNativePointerWindow;
    }
    for (MosaicRunnerNativeWindowState* state in MosaicRunnerWindowStatesInZOrder(YES)) {
        UIWindow* window = state.window;
        if (!MosaicRunnerWindowVisible(window)) continue;
        if (CGRectContainsPoint(MosaicRunnerWindowFrame(window), screenPoint)) return window;
    }
    if (MosaicRunnerWindowVisible(gMosaicNativeKeyWindow)) return gMosaicNativeKeyWindow;
    for (MosaicRunnerNativeWindowState* state in MosaicRunnerWindowStatesInZOrder(YES)) {
        if (MosaicRunnerWindowVisible(state.window)) return state.window;
    }
    return nil;
}

static CGPoint MosaicRunnerLocalPoint(UIWindow* window, CGPoint screenPoint) {
    if (window == nil) return screenPoint;
    CGPoint local = [window convertPoint:screenPoint fromWindow:nil];
    CGSize bounds = window.bounds.size;
    local.x = MIN(MAX(local.x, 0.0), MAX(0.0, bounds.width - 0.001));
    local.y = MIN(MAX(local.y, 0.0), MAX(0.0, bounds.height - 0.001));
    return local;
}

static NSString* MosaicRunnerInlineText(const MosaicInputRingRecord* record) {
    if (record == NULL || record->character_length == 0 ||
        record->character_length > MOSAIC_INPUT_RING_CHARACTER_BYTES) return @"";
    NSData* data = [NSData dataWithBytes:record->characters length:record->character_length];
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";
}

static NSData* MosaicRunnerReadSidecarAt(int directoryFD, NSString* filename) {
    if (directoryFD < 0 || filename.length == 0) return nil;
    int fd = openat(directoryFD, filename.UTF8String,
                    O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return nil;

    struct stat attributes;
    if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
        attributes.st_size < 0 ||
        (uint64_t)attributes.st_size > (uint64_t)kMosaicNativeTextSidecarMaximumBytes) {
        close(fd);
        return nil;
    }

    const size_t length = (size_t)attributes.st_size;
    NSMutableData* data = [NSMutableData dataWithLength:length];
    uint8_t* bytes = (uint8_t*)data.mutableBytes;
    size_t offset = 0;
    while (offset < length) {
        ssize_t count = read(fd, bytes + offset, length - offset);
        if (count < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (count == 0) break;
        offset += (size_t)count;
    }
    close(fd);
    if (offset != length) return nil;
    return data;
}

static NSString* MosaicRunnerSidecarText(const MosaicInputRingRecord* record) {
    if (record == NULL || (record->flags & MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR) == 0) return nil;
    NSString* token = MosaicRunnerInlineText(record);
    NSString* key = gMosaicNativeInputKey;
    NSString* group = MosaicRunnerAppGroupIdentifier();
    if (!MosaicRunnerSafeName(token) || !MosaicRunnerSafeName(key) || group.length == 0) return nil;

    int textFD = MosaicRunnerOpenTransportDirectory(group, "input-text");
    if (textFD < 0) return nil;
    int sessionFD = openat(textFD, key.UTF8String,
                           O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(textFD);
    if (sessionFD < 0) return nil;

    NSString* filename = [token stringByAppendingString:@".utf8"];
    NSData* data = MosaicRunnerReadSidecarAt(sessionFD, filename);
    if (data != nil) (void)unlinkat(sessionFD, filename.UTF8String, 0);
    close(sessionFD);
    return data != nil
        ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding]
        : nil;
}

static NSString* MosaicRunnerTextForRecord(const MosaicInputRingRecord* record) {
    if (record == NULL) return @"";
    if ((record->flags & MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR) != 0) {
        return MosaicRunnerSidecarText(record) ?: @"";
    }
    return MosaicRunnerInlineText(record);
}

static void MosaicRunnerAdjustScroll(UIScrollView* scrollView, double deltaX, double deltaY) {
    if (scrollView == nil) return;
    UIEdgeInsets inset = scrollView.adjustedContentInset;
    const CGFloat minimumX = -inset.left;
    const CGFloat minimumY = -inset.top;
    const CGFloat maximumX = MAX(minimumX,
        scrollView.contentSize.width - scrollView.bounds.size.width + inset.right);
    const CGFloat maximumY = MAX(minimumY,
        scrollView.contentSize.height - scrollView.bounds.size.height + inset.bottom);
    CGPoint offset = scrollView.contentOffset;
    offset.x = MIN(MAX(offset.x + (CGFloat)deltaX, minimumX), maximumX);
    offset.y = MIN(MAX(offset.y + (CGFloat)deltaY, minimumY), maximumY);
    [scrollView setContentOffset:offset animated:NO];
}

static void MosaicRunnerCommitCollectionSelection(UIView* target) {
    UIView* current = target;
    UITableViewCell* tableCell = nil;
    UICollectionViewCell* collectionCell = nil;
    while (current != nil) {
        if (tableCell == nil && [current isKindOfClass:UITableViewCell.class]) {
            tableCell = (UITableViewCell*)current;
        }
        if (collectionCell == nil && [current isKindOfClass:UICollectionViewCell.class]) {
            collectionCell = (UICollectionViewCell*)current;
        }
        current = current.superview;
    }

    if (tableCell != nil) {
        UIView* parent = tableCell.superview;
        while (parent != nil && ![parent isKindOfClass:UITableView.class]) parent = parent.superview;
        UITableView* table = [parent isKindOfClass:UITableView.class] ? (UITableView*)parent : nil;
        NSIndexPath* indexPath = [table indexPathForCell:tableCell];
        if (indexPath != nil) {
            [table selectRowAtIndexPath:indexPath animated:NO scrollPosition:UITableViewScrollPositionNone];
            id<UITableViewDelegate> delegate = table.delegate;
            if ([delegate respondsToSelector:@selector(tableView:didSelectRowAtIndexPath:)]) {
                [delegate tableView:table didSelectRowAtIndexPath:indexPath];
            }
        }
        return;
    }

    if (collectionCell != nil) {
        UIView* parent = collectionCell.superview;
        while (parent != nil && ![parent isKindOfClass:UICollectionView.class]) parent = parent.superview;
        UICollectionView* collection = [parent isKindOfClass:UICollectionView.class]
            ? (UICollectionView*)parent : nil;
        NSIndexPath* indexPath = [collection indexPathForCell:collectionCell];
        if (indexPath != nil) {
            [collection selectItemAtIndexPath:indexPath animated:NO
                                scrollPosition:UICollectionViewScrollPositionNone];
            id<UICollectionViewDelegate> delegate = collection.delegate;
            if ([delegate respondsToSelector:@selector(collectionView:didSelectItemAtIndexPath:)]) {
                [delegate collectionView:collection didSelectItemAtIndexPath:indexPath];
            }
        }
    }
}

static UIWindow* MosaicRunnerKeyboardWindow(void) {
    if (MosaicRunnerWindowVisible(gMosaicNativeKeyWindow)) return gMosaicNativeKeyWindow;
    for (MosaicRunnerNativeWindowState* state in MosaicRunnerWindowStatesInZOrder(YES)) {
        if (MosaicRunnerWindowVisible(state.window)) return state.window;
    }
    return nil;
}

static void MosaicRunnerDeliverNativeInput(const MosaicInputRingRecord* record) {
    if (record == NULL || !isfinite(record->x) || !isfinite(record->y) ||
        !isfinite(record->delta_x) || !isfinite(record->delta_y)) return;

    const CGPoint screenPoint = CGPointMake((CGFloat)record->x, (CGFloat)record->y);
    UIWindow* window = nil;
    CGPoint point = CGPointZero;
    UIView* hit = nil;
    if (record->kind == MOSAIC_INPUT_RING_KIND_KEY_DOWN ||
        record->kind == MOSAIC_INPUT_RING_KIND_KEY_UP ||
        record->kind == MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED) {
        window = MosaicRunnerKeyboardWindow();
    } else {
        window = MosaicRunnerFrontWindowAtPoint(screenPoint);
        point = MosaicRunnerLocalPoint(window, screenPoint);
        hit = [window hitTest:point withEvent:nil];
    }
    if (window == nil) return;

    switch (record->kind) {
        case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN: {
            gMosaicNativePointerWindow = window;
            MosaicRunnerNativeWindowState* state = MosaicRunnerStateForWindow(window, YES);
            state.order = ++gMosaicNativeNextWindowOrder;
            gMosaicPressedView = hit;
            gMosaicLastPointerPoint = point;
            UIControl* control = MosaicRunnerControlForView(hit);
            control.highlighted = YES;
            if ([hit canBecomeFirstResponder]) [hit becomeFirstResponder];
            break;
        }
        case MOSAIC_INPUT_RING_KIND_MOUSE_MOVE: {
            if (record->buttons != 0 && gMosaicPressedView != nil) {
                UIScrollView* scroll = MosaicRunnerScrollViewForView(gMosaicPressedView);
                if (scroll != nil) {
                    CGPoint delta = CGPointMake(point.x - gMosaicLastPointerPoint.x,
                                                point.y - gMosaicLastPointerPoint.y);
                    MosaicRunnerAdjustScroll(scroll, -delta.x, -delta.y);
                } else if ([gMosaicPressedView isKindOfClass:UISlider.class]) {
                    UISlider* slider = (UISlider*)gMosaicPressedView;
                    CGFloat x = [slider convertPoint:point fromView:window].x;
                    CGFloat fraction = slider.bounds.size.width > 0.0
                        ? MIN(MAX(x / slider.bounds.size.width, 0.0), 1.0) : 0.0;
                    slider.value = slider.minimumValue +
                        fraction * (slider.maximumValue - slider.minimumValue);
                    [slider sendActionsForControlEvents:UIControlEventValueChanged];
                }
                gMosaicLastPointerPoint = point;
            }
            break;
        }
        case MOSAIC_INPUT_RING_KIND_MOUSE_UP: {
            UIControl* control = MosaicRunnerControlForView(gMosaicPressedView);
            control.highlighted = NO;
            BOOL inside = gMosaicPressedView != nil &&
                (hit == gMosaicPressedView || [hit isDescendantOfView:gMosaicPressedView] ||
                 [gMosaicPressedView isDescendantOfView:hit]);
            if (inside && [control isKindOfClass:UISwitch.class]) {
                UISwitch* toggle = (UISwitch*)control;
                [toggle setOn:!toggle.isOn animated:YES];
                [toggle sendActionsForControlEvents:UIControlEventValueChanged];
            } else if (inside && control != nil) {
                [control sendActionsForControlEvents:UIControlEventTouchUpInside |
                                                     UIControlEventPrimaryActionTriggered];
            } else if (inside) {
                MosaicRunnerCommitCollectionSelection(gMosaicPressedView);
                if ([gMosaicPressedView canBecomeFirstResponder]) [gMosaicPressedView becomeFirstResponder];
            }
            gMosaicPressedView = nil;
            gMosaicNativePointerWindow = nil;
            break;
        }
        case MOSAIC_INPUT_RING_KIND_SCROLL:
            MosaicRunnerAdjustScroll(MosaicRunnerScrollViewForView(hit),
                                     record->delta_x, record->delta_y);
            break;
        case MOSAIC_INPUT_RING_KIND_KEY_DOWN: {
            UIView* responder = MosaicRunnerFindFirstResponder(window);
            NSString* text = MosaicRunnerTextForRecord(record);
            if (record->key_code == 51 && [responder respondsToSelector:@selector(deleteBackward)]) {
                [(id<UIKeyInput>)responder deleteBackward];
            } else if (text.length > 0 && [responder respondsToSelector:@selector(insertText:)]) {
                [(id<UIKeyInput>)responder insertText:text];
            }
            break;
        }
        case MOSAIC_INPUT_RING_KIND_KEY_UP:
        case MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED:
        default:
            break;
    }
}

static void MosaicRunnerDrainNativeInput(void);

static void MosaicRunnerDetachNativeInputRing(void) {
    if (gMosaicNativeInputNotifyToken >= 0) {
        notify_cancel(gMosaicNativeInputNotifyToken);
        gMosaicNativeInputNotifyToken = -1;
    }
    if (gMosaicNativeInputRing != NULL && gMosaicNativeInputRingLength > 0) {
        mosaic_input_ring_set_consumer_ready(gMosaicNativeInputRing, 0);
        munmap(gMosaicNativeInputRing, gMosaicNativeInputRingLength);
    }
    if (gMosaicNativeInputFD >= 0) close(gMosaicNativeInputFD);
    gMosaicNativeInputFD = -1;
    gMosaicNativeInputRing = NULL;
    gMosaicNativeInputRingLength = 0;
    gMosaicNativeInputKey = nil;
}

static BOOL MosaicRunnerCreateFreshRingAt(int directoryFD,
                                          const char* filename,
                                          int* outputFD,
                                          MosaicInputRing** outputRing) {
    if (directoryFD < 0 || filename == NULL || outputFD == NULL || outputRing == NULL) return NO;
    int fd = openat(directoryFD, filename,
                    O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return NO;
    const size_t length = mosaic_input_ring_bytes();
    if (ftruncate(fd, (off_t)length) != 0) {
        close(fd);
        (void)unlinkat(directoryFD, filename, 0);
        return NO;
    }
    void* address = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        (void)unlinkat(directoryFD, filename, 0);
        return NO;
    }
    MosaicInputRing* ring = (MosaicInputRing*)address;
    mosaic_input_ring_initialize(ring);
    *outputFD = fd;
    *outputRing = ring;
    return YES;
}

static BOOL MosaicRunnerPrepareRingAt(int directoryFD,
                                      const char* filename,
                                      int* outputFD,
                                      MosaicInputRing** outputRing) {
    if (MosaicRunnerCreateFreshRingAt(directoryFD, filename, outputFD, outputRing)) return YES;

    int fd = openat(directoryFD, filename, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return NO;
    struct stat attributes;
    const size_t length = mosaic_input_ring_bytes();
    if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode)) {
        close(fd);
        return NO;
    }
    if (attributes.st_size < 0 || (uint64_t)attributes.st_size != (uint64_t)length) {
        close(fd);
        if (unlinkat(directoryFD, filename, 0) != 0) return NO;
        return MosaicRunnerCreateFreshRingAt(directoryFD, filename, outputFD, outputRing);
    }

    void* address = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        return NO;
    }
    MosaicInputRing* ring = (MosaicInputRing*)address;
    if (!mosaic_input_ring_is_valid(ring)) {
        const uint32_t magic = __atomic_load_n(&ring->magic, __ATOMIC_ACQUIRE);
        munmap(address, length);
        close(fd);
        // A zero magic can be a producer-side ftruncate/initialization race.
        if (magic == 0u) return NO;
        if (unlinkat(directoryFD, filename, 0) != 0) return NO;
        return MosaicRunnerCreateFreshRingAt(directoryFD, filename, outputFD, outputRing);
    }

    *outputFD = fd;
    *outputRing = ring;
    return YES;
}

static void MosaicRunnerArmNativeInput(void) {
    MosaicInputRing* ring = gMosaicNativeInputRing;
    if (ring == NULL || !mosaic_input_ring_consumer_is_ready(ring)) return;
    if (mosaic_input_ring_pending(ring) != 0u) {
        dispatch_async(dispatch_get_main_queue(), ^{ MosaicRunnerDrainNativeInput(); });
        return;
    }
    if (!mosaic_input_ring_prepare_consumer_sleep(ring) &&
        mosaic_input_ring_pending(ring) != 0u) {
        dispatch_async(dispatch_get_main_queue(), ^{ MosaicRunnerDrainNativeInput(); });
    }
}

static BOOL MosaicRunnerInstallNativeInputDoorbell(NSString* key) {
    if (!MosaicRunnerSafeName(key)) return NO;
    NSString* name = [kMosaicFastInputNotifyPrefix stringByAppendingString:key];
    if (name.length == 0) return NO;
    int token = -1;
    uint32_t status = notify_register_dispatch(name.UTF8String, &token,
                                                dispatch_get_main_queue(), ^(int incomingToken) {
        (void)incomingToken;
        MosaicInputRing* ring = gMosaicNativeInputRing;
        if (ring != NULL) mosaic_input_ring_consumer_did_wake(ring);
        MosaicRunnerDrainNativeInput();
    });
    if (status != NOTIFY_STATUS_OK || token < 0) return NO;
    gMosaicNativeInputNotifyToken = token;
    return YES;
}

static BOOL MosaicRunnerAttachNativeInputRing(void) {
    NSString* key = MosaicRunnerSafeInputKey();
    NSString* group = MosaicRunnerAppGroupIdentifier();
    if (key.length == 0 || group.length == 0) return NO;
    if (gMosaicNativeInputRing != NULL && [gMosaicNativeInputKey isEqualToString:key] &&
        mosaic_input_ring_is_valid(gMosaicNativeInputRing)) return YES;
    MosaicRunnerDetachNativeInputRing();

    int inputFD = MosaicRunnerOpenTransportDirectory(group, "input");
    if (inputFD < 0) return NO;
    NSString* filename = [key stringByAppendingString:@".ring"];
    int fd = -1;
    MosaicInputRing* ring = NULL;
    BOOL prepared = MosaicRunnerPrepareRingAt(inputFD, filename.UTF8String, &fd, &ring);
    close(inputFD);
    if (!prepared) return NO;

    gMosaicNativeInputFD = fd;
    gMosaicNativeInputRing = ring;
    gMosaicNativeInputRingLength = mosaic_input_ring_bytes();
    gMosaicNativeInputKey = [key copy];
    mosaic_input_ring_set_consumer_ready(ring, 1);
    BOOL doorbell = MosaicRunnerInstallNativeInputDoorbell(key);
    fprintf(stderr, "[MosaicUIKit] input ring attached key=%s abi=%u wake=%s\n",
            key.UTF8String, MOSAIC_INPUT_RING_VERSION, doorbell ? "darwin" : "display-link-fallback");
    MosaicRunnerArmNativeInput();
    return YES;
}

static void MosaicRunnerDrainNativeInput(void) {
    if (!MosaicRunnerIsNativeMobileGuest() || !MosaicRunnerAttachNativeInputRing()) return;
    MosaicInputRingRecord record;
    NSUInteger count = 0;
    while (count < kMosaicNativeInputDrainLimit &&
           mosaic_input_ring_pop(gMosaicNativeInputRing, &record)) {
        MosaicRunnerDeliverNativeInput(&record);
        ++count;
    }
    if (mosaic_input_ring_pending(gMosaicNativeInputRing) != 0u) {
        dispatch_async(dispatch_get_main_queue(), ^{ MosaicRunnerDrainNativeInput(); });
    } else {
        MosaicRunnerArmNativeInput();
    }
}

#pragma mark - Native runtime lifecycle

static void MosaicRunnerStartNativeRuntimeBridge(void) {
    if (gMosaicWindowVisibleObserver != nil) return;
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    gMosaicWindowVisibleObserver = [center addObserverForName:UIWindowDidBecomeVisibleNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* notification) {
            MosaicRunnerRememberGuestWindow(notification, YES);
        }];
    gMosaicWindowKeyObserver = [center addObserverForName:UIWindowDidBecomeKeyNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* notification) {
            MosaicRunnerRememberGuestWindow(notification, YES);
        }];
    gMosaicWindowHiddenObserver = [center addObserverForName:UIWindowDidBecomeHiddenNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* notification) {
            MosaicRunnerHideGuestWindow(notification);
        }];
}

/// Called after the generation-bound runner environment is installed and before
/// dyld transfers control to the native application. Keeping activation
/// separate from main-bundle installation avoids reading stale/missing transport
/// environment while the runner is still staging the request.
void MosaicRunnerActivateNativeRuntimeBridge(void) {
    if (!MosaicRunnerIsNativeMobileGuest()) return;
    MosaicRunnerStartNativeRuntimeBridge();
    (void)MosaicRunnerAttachNativeInputRing();
}

void MosaicRunnerShutdownNativeRuntimeBridge(void) {
    if (!MosaicRunnerIsNativeMobileGuest()) return;
    if (gMosaicNativeDisplayLink != nil) {
        [gMosaicNativeDisplayLink invalidate];
        gMosaicNativeDisplayLink = nil;
    }
    for (MosaicRunnerNativeWindowState* state in gMosaicNativeWindows.allValues) {
        if (state.announced) MosaicRunnerAnnounceWindow(state, 0, 0, 0, NO, NO);
    }
    [gMosaicNativeWindows removeAllObjects];
    gMosaicNativeNextWindowOrder = 0;
    gMosaicNativeKeyWindow = nil;
    gMosaicNativePointerWindow = nil;
    gMosaicPressedView = nil;
    gMosaicNativeWindowBackendLogged = NO;
    MosaicRunnerDetachNativeInputRing();

    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    if (gMosaicWindowVisibleObserver != nil) [center removeObserver:gMosaicWindowVisibleObserver];
    if (gMosaicWindowKeyObserver != nil) [center removeObserver:gMosaicWindowKeyObserver];
    if (gMosaicWindowHiddenObserver != nil) [center removeObserver:gMosaicWindowHiddenObserver];
    gMosaicWindowVisibleObserver = nil;
    gMosaicWindowKeyObserver = nil;
    gMosaicWindowHiddenObserver = nil;
    gMosaicNativeDisplayLinkTarget = nil;
}

/// Installs the staged native application bundle as Foundation's main bundle
/// before the guest image is loaded. Window/input backend activation happens
/// later, after the generation-bound environment has been committed by Swift.
int MosaicRunnerInstallGuestMainBundle(const char* bundlePath) {
    if (bundlePath == NULL || bundlePath[0] == '\0') return 0;
    NSString* path = [NSString stringWithUTF8String:bundlePath];
    NSBundle* bundle = [NSBundle bundleWithPath:path];
    if (bundle == nil || bundle.bundleIdentifier.length == 0) return 0;

    Method mainBundleMethod = class_getClassMethod(NSBundle.class, @selector(mainBundle));
    if (mainBundleMethod == NULL) return 0;
    gMosaicGuestMainBundle = bundle;
    method_setImplementation(mainBundleMethod, (IMP)MosaicRunnerGuestMainBundle);
    return 1;
}

#pragma mark - Runner performance telemetry

static double MosaicRunnerTimevalSeconds(struct timeval value) {
    return (double)value.tv_sec + (double)value.tv_usec / 1000000.0;
}

static double MosaicRunnerCPUSeconds(void) {
    struct rusage usage = {0};
    if (getrusage(RUSAGE_SELF, &usage) != 0) return NAN;
    return MosaicRunnerTimevalSeconds(usage.ru_utime) +
           MosaicRunnerTimevalSeconds(usage.ru_stime);
}

static double MosaicRunnerMonotonicSeconds(void) {
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return NAN;
    return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static void MosaicRunnerPublishCPU(void) {
    if (getenv("MOSAIC_GUEST_FRAME_KEY") == NULL) return;

    const double cpuSeconds = MosaicRunnerCPUSeconds();
    const double wallSeconds = MosaicRunnerMonotonicSeconds();
    if (!isfinite(cpuSeconds) || !isfinite(wallSeconds)) return;

    if (isfinite(gMosaicPreviousCPUSeconds) && isfinite(gMosaicPreviousWallSeconds)) {
        const double cpuDelta = cpuSeconds - gMosaicPreviousCPUSeconds;
        const double wallDelta = wallSeconds - gMosaicPreviousWallSeconds;
        if (cpuDelta >= 0.0 && wallDelta > 0.0) {
            const double percent = (cpuDelta / wallDelta) * 100.0;
            fprintf(stderr, "[MosaicRunner] heartbeat cpu=%.1f source=performance-hud\n",
                    fmax(0.0, percent));
        }
    }

    gMosaicPreviousCPUSeconds = cpuSeconds;
    gMosaicPreviousWallSeconds = wallSeconds;
}

__attribute__((constructor))
static void MosaicRunnerStartPerformanceTelemetry(void) {
    dispatch_queue_t queue = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
    gMosaicPerformanceTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    if (gMosaicPerformanceTimer == NULL) return;

    dispatch_source_set_timer(gMosaicPerformanceTimer,
                              dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                              2 * NSEC_PER_SEC,
                              200 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(gMosaicPerformanceTimer, ^{
        MosaicRunnerPublishCPU();
    });
    dispatch_resume(gMosaicPerformanceTimer);
}
