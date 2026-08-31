/*
 * Mosaic — isolated runner process support.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: runner telemetry plus native Apple guest presentation/input adapters.
 * Changelog:
 * - 2026-08-31: keep failed text sidecars from leaking transport tokens to UIKit.
 * - 2026-08-31: harden native input traversal with no-follow directory FDs.
 * - 2026-08-31: use Input Ring v3 Darwin doorbells for event-driven UIKit input.
 * - 2026-08-31: publish UIKit windows through Mosaic's IOSurface compositor protocol.
 * - 2026-08-31: consume Mosaic input-ring v3 directly for native UIKit interaction.
 * - 2026-08-31: expose native guest main-bundle context for iOS/iPadOS execution.
 * - 2026-08-30: initial process CPU telemetry for the per-app performance HUD.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOSurface/IOSurfaceRef.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>

#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <notify.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../../src/core/include/mosaic/core/InputRing.h"

static dispatch_source_t gMosaicPerformanceTimer;
static dispatch_source_t gMosaicNativeRuntimeTimer;
static double gMosaicPreviousCPUSeconds = NAN;
static double gMosaicPreviousWallSeconds = NAN;
static NSBundle* gMosaicGuestMainBundle;
static UIWindow* gMosaicNativeGuestWindow;
static id gMosaicWindowVisibleObserver;
static id gMosaicWindowKeyObserver;

static IOSurfaceRef gMosaicNativeSurfaces[2];
static size_t gMosaicNativeSurfaceWidth;
static size_t gMosaicNativeSurfaceHeight;
static NSUInteger gMosaicNativeSurfaceIndex;
static BOOL gMosaicNativeSurfaceLogged;
static NSUInteger gMosaicNativeRuntimeTick;

static int gMosaicNativeInputFD = -1;
static MosaicInputRing* gMosaicNativeInputRing;
static size_t gMosaicNativeInputRingLength;
static NSString* gMosaicNativeInputKey;
static int gMosaicNativeInputNotifyToken = -1;
static UIView* gMosaicPressedView;
static CGPoint gMosaicLastPointerPoint;

static const NSUInteger kMosaicNativeInputDrainLimit = 256;
static const NSUInteger kMosaicNativeTextSidecarMaximumBytes = 1024 * 1024;
static const CGFloat kMosaicNativeMaximumSurfaceDimension = 4096.0;
static NSString* const kMosaicFastInputNotifyPrefix = @"dev.mosaic.fastinput.";

static BOOL MosaicRunnerIsNativeMobileGuest(void) {
    const char* kind = getenv("MOSAIC_GUEST_KIND");
    return kind != NULL && strcmp(kind, "uikit") == 0;
}

static BOOL MosaicRunnerSafeName(NSString* value) {
    if (value.length == 0) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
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

static void MosaicRunnerRememberGuestWindow(NSNotification* notification) {
    UIWindow* window = [notification.object isKindOfClass:UIWindow.class]
        ? (UIWindow*)notification.object : nil;
    if (window == nil) return;
    if (window.windowLevel != UIWindowLevelNormal && gMosaicNativeGuestWindow != nil) return;
    gMosaicNativeGuestWindow = window;
}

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

static CGPoint MosaicRunnerWindowPoint(double x, double y) {
    UIWindow* window = gMosaicNativeGuestWindow;
    if (window == nil || gMosaicNativeSurfaceWidth == 0 || gMosaicNativeSurfaceHeight == 0) {
        return CGPointMake((CGFloat)x, (CGFloat)y);
    }
    const CGSize bounds = window.bounds.size;
    const CGFloat mappedX = (CGFloat)(x / (double)gMosaicNativeSurfaceWidth) * bounds.width;
    const CGFloat mappedY = (CGFloat)(y / (double)gMosaicNativeSurfaceHeight) * bounds.height;
    return CGPointMake(MIN(MAX(mappedX, 0.0), MAX(0.0, bounds.width - 0.001)),
                       MIN(MAX(mappedY, 0.0), MAX(0.0, bounds.height - 0.001)));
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

static void MosaicRunnerDeliverNativeInput(const MosaicInputRingRecord* record) {
    if (record == NULL || gMosaicNativeGuestWindow == nil) return;
    UIWindow* window = gMosaicNativeGuestWindow;
    CGPoint point = MosaicRunnerWindowPoint(record->x, record->y);
    UIView* hit = [window hitTest:point withEvent:nil];

    switch (record->kind) {
        case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN: {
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
        // A zero magic can be a host-side ftruncate/initialization race. Retry
        // on the next drain instead of replacing an inode being initialized.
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
            key.UTF8String, MOSAIC_INPUT_RING_VERSION, doorbell ? "darwin" : "timer");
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

static IOSurfaceRef MosaicRunnerCreateNativeSurface(size_t width, size_t height) {
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @(width),
        (__bridge NSString*)kIOSurfaceHeight: @(height),
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @(width * 4),
        (__bridge NSString*)kIOSurfaceAllocSize: @(width * height * 4),
        (__bridge NSString*)kIOSurfacePixelFormat: @((uint32_t)0x42475241),
        (__bridge NSString*)kIOSurfaceIsGlobal: @YES,
    };
    return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

static BOOL MosaicRunnerPrepareNativeSurfaces(size_t width, size_t height) {
    if (width == 0 || height == 0) return NO;
    if (gMosaicNativeSurfaceWidth == width && gMosaicNativeSurfaceHeight == height &&
        gMosaicNativeSurfaces[0] != NULL && gMosaicNativeSurfaces[1] != NULL) return YES;
    for (NSUInteger index = 0; index < 2; ++index) {
        if (gMosaicNativeSurfaces[index] != NULL) {
            CFRelease(gMosaicNativeSurfaces[index]);
            gMosaicNativeSurfaces[index] = NULL;
        }
    }
    for (NSUInteger index = 0; index < 2; ++index) {
        gMosaicNativeSurfaces[index] = MosaicRunnerCreateNativeSurface(width, height);
        if (gMosaicNativeSurfaces[index] == NULL) return NO;
    }
    gMosaicNativeSurfaceWidth = width;
    gMosaicNativeSurfaceHeight = height;
    gMosaicNativeSurfaceIndex = 0;
    return YES;
}

static void MosaicRunnerPublishNativeFrame(void) {
    if (!MosaicRunnerIsNativeMobileGuest()) return;
    UIWindow* window = gMosaicNativeGuestWindow;
    NSString* inputKey = MosaicRunnerSafeInputKey();
    if (window == nil || window.hidden || window.alpha <= 0.0 || inputKey.length == 0) return;
    CGSize points = window.bounds.size;
    if (points.width <= 0.0 || points.height <= 0.0) return;

    CGFloat scale = window.screen.scale > 0.0 ? window.screen.scale : 1.0;
    scale = MIN(scale, 2.0);
    const CGFloat largest = MAX(points.width * scale, points.height * scale);
    if (largest > kMosaicNativeMaximumSurfaceDimension) {
        scale *= kMosaicNativeMaximumSurfaceDimension / largest;
    }
    size_t width = (size_t)MAX(1.0, floor(points.width * scale));
    size_t height = (size_t)MAX(1.0, floor(points.height * scale));
    if (!MosaicRunnerPrepareNativeSurfaces(width, height)) return;

    gMosaicNativeSurfaceIndex = (gMosaicNativeSurfaceIndex + 1) % 2;
    IOSurfaceRef surface = gMosaicNativeSurfaces[gMosaicNativeSurfaceIndex];
    if (IOSurfaceLock(surface, 0, NULL) != kIOReturnSuccess) return;
    void* base = IOSurfaceGetBaseAddress(surface);
    size_t bytesPerRow = IOSurfaceGetBytesPerRow(surface);
    if (base == NULL || bytesPerRow < width * 4) {
        IOSurfaceUnlock(surface, 0, NULL);
        return;
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(base, width, height, 8, bytesPerRow,
        colorSpace, kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGColorSpaceRelease(colorSpace);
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

    IOSurfaceID surfaceID = IOSurfaceGetID(surface);
    fprintf(stdout, "__MOSAIC_METAL_SURFACE__%u,%zu,%zu,%s\n",
            (unsigned int)surfaceID, width, height, inputKey.UTF8String);
    fflush(stdout);
    if (!gMosaicNativeSurfaceLogged) {
        gMosaicNativeSurfaceLogged = YES;
        fprintf(stderr, "[MosaicUIKit] IOSurface presentation active id=%u size=%zux%zu\n",
                (unsigned int)surfaceID, width, height);
    }
}

static void MosaicRunnerStartNativeRuntimeBridge(void) {
    if (gMosaicNativeRuntimeTimer != nil) return;
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    gMosaicWindowVisibleObserver = [center addObserverForName:UIWindowDidBecomeVisibleNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* notification) {
            MosaicRunnerRememberGuestWindow(notification);
        }];
    gMosaicWindowKeyObserver = [center addObserverForName:UIWindowDidBecomeKeyNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* notification) {
            MosaicRunnerRememberGuestWindow(notification);
        }];

    gMosaicNativeRuntimeTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                        dispatch_get_main_queue());
    if (gMosaicNativeRuntimeTimer == nil) return;
    dispatch_source_set_timer(gMosaicNativeRuntimeTimer,
                              dispatch_time(DISPATCH_TIME_NOW, 0),
                              NSEC_PER_SEC / 60,
                              NSEC_PER_MSEC * 2);
    dispatch_source_set_event_handler(gMosaicNativeRuntimeTimer, ^{
        // Input normally arrives through the Darwin doorbell. Keep this drain
        // as a resilience path for notify registration/post failures.
        MosaicRunnerDrainNativeInput();
        ++gMosaicNativeRuntimeTick;
        if ((gMosaicNativeRuntimeTick & 1u) == 0u) MosaicRunnerPublishNativeFrame();
    });
    dispatch_resume(gMosaicNativeRuntimeTimer);
}

/// Installs the staged native application bundle as Foundation's main bundle
/// before the guest image is loaded. Runner processes are generation-scoped,
/// so the override and native adapters cannot leak across application leases.
int MosaicRunnerInstallGuestMainBundle(const char* bundlePath) {
    if (bundlePath == NULL || bundlePath[0] == '\0') return 0;
    NSString* path = [NSString stringWithUTF8String:bundlePath];
    NSBundle* bundle = [NSBundle bundleWithPath:path];
    if (bundle == nil || bundle.bundleIdentifier.length == 0) return 0;

    Method mainBundleMethod = class_getClassMethod(NSBundle.class, @selector(mainBundle));
    if (mainBundleMethod == NULL) return 0;
    gMosaicGuestMainBundle = bundle;
    method_setImplementation(mainBundleMethod, (IMP)MosaicRunnerGuestMainBundle);
    MosaicRunnerStartNativeRuntimeBridge();
    return 1;
}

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
