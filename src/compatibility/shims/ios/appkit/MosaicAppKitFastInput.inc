/*
 * Mosaic — AppKit low-latency input consumer implementation include.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps the host's SPSC input ring and drains it on the guest main run
 * loop without changing the slower JSON control-plane polling cadence.
 * Included privately by MosaicAppKitInput.m through the transport companion
 * include so the explicit MosaicAOT source graph stays unchanged.
 * Changelog:
 * - 2026-08-29: adapt the ring drain from 120 Hz active to 30 Hz idle.
 * - 2026-08-29: protect ring mmap/attach/watcher paths with no-follow openat traversal.
 * - 2026-08-29: traverse text sidecars through no-follow openat directory FDs.
 * - 2026-08-29: consume bounded large-text sidecars in FIFO ring order.
 * - 2026-08-29: make the private transport include self-contained for C declarations.
 * - 2026-08-29: use standard C zero initialization in the Objective-C transport unit.
 * - 2026-08-29: dispatch binary records directly into NSEvent without JSON containers.
 * - 2026-08-29: harden ring-creation wakeup against ftruncate/initialization races.
 * - 2026-08-29: initial mmap consumer, directory wakeup and 120 Hz drain.
 */

#include "../../../../core/include/mosaic/core/InputRing.h"

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static const NSUInteger kMosaicFastInputTextSidecarMaximumBytes = 1024 * 1024;
static const NSTimeInterval kMosaicFastInputActiveInterval = 1.0 / 120.0;
static const NSTimeInterval kMosaicFastInputIdleInterval = 1.0 / 30.0;
static const NSUInteger kMosaicFastInputTicksBeforeIdle = 30;

static MosaicInputRing* MosaicFastInputRing = NULL;
static size_t MosaicFastInputRingLength = 0;
static NSTimer* MosaicFastInputTimer;
static dispatch_source_t MosaicFastInputDirectorySource;
static BOOL MosaicFastInputRetryScheduled = NO;
static BOOL MosaicFastInputLogged = NO;
static BOOL MosaicFastInputUsingIdleRate = NO;
static NSUInteger MosaicFastInputEmptyTicks = 0;

static int MosaicFastInputOpenDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    return openat(parentFD, name,
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

static int MosaicFastInputOpenOrCreateDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    (void)mkdirat(parentFD, name, 0700);
    return MosaicFastInputOpenDirectoryAt(parentFD, name);
}

/// Opens MosaicRunner/<transportDirectory> by walking every path component as
/// a directory FD. No intermediate symlink is ever followed. `create` is used
/// by the pre-ring watcher so it can exist before the host publishes a ring.
static int MosaicFastInputOpenTransportDirectory(const char* transportDirectory,
                                                 BOOL create) {
    NSURL* container = MosaicRunnerContainerURL();
    if (container == nil || transportDirectory == NULL) return -1;
    int groupFD = open(container.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return -1;
    int runnerFD = create
        ? MosaicFastInputOpenOrCreateDirectoryAt(groupFD, "MosaicRunner")
        : MosaicFastInputOpenDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return -1;
    int transportFD = create
        ? MosaicFastInputOpenOrCreateDirectoryAt(runnerFD, transportDirectory)
        : MosaicFastInputOpenDirectoryAt(runnerFD, transportDirectory);
    close(runnerFD);
    return transportFD;
}

static NSString* MosaicFastInputRingFilename(void) {
    NSString* guestKey = MosaicMenuSafeGuestKey();
    return guestKey.length > 0 ? [guestKey stringByAppendingString:@".ring"] : nil;
}

static void MosaicFastInputUnmap(void) {
    if (MosaicFastInputRing != NULL && MosaicFastInputRingLength > 0) {
        munmap(MosaicFastInputRing, MosaicFastInputRingLength);
    }
    MosaicFastInputRing = NULL;
    MosaicFastInputRingLength = 0;
}

static BOOL MosaicFastInputTryMap(void) {
    if (MosaicFastInputRing != NULL && mosaic_input_ring_is_valid(MosaicFastInputRing)) {
        return YES;
    }
    MosaicFastInputUnmap();

    int inputFD = MosaicFastInputOpenTransportDirectory("input", NO);
    if (inputFD < 0) return NO;
    NSString* filename = MosaicFastInputRingFilename();
    if (filename.length == 0) {
        close(inputFD);
        return NO;
    }
    int fd = openat(inputFD, filename.UTF8String,
                    O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    close(inputFD);
    if (fd < 0) return NO;

    struct stat attributes;
    const size_t expected = mosaic_input_ring_bytes();
    if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
        attributes.st_size < 0 ||
        (uint64_t)attributes.st_size != (uint64_t)expected) {
        close(fd);
        return NO;
    }

    void* address = mmap(NULL, expected, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (address == MAP_FAILED) return NO;

    MosaicInputRing* ring = (MosaicInputRing*)address;
    if (!mosaic_input_ring_is_valid(ring)) {
        munmap(address, expected);
        return NO;
    }
    MosaicFastInputRing = ring;
    MosaicFastInputRingLength = expected;
    return YES;
}

static BOOL MosaicFastInputSidecarTokenIsSafe(NSString* token) {
    if (token.length == 0 || token.length > MOSAIC_INPUT_RING_CHARACTER_BYTES) return NO;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    for (NSUInteger index = 0; index < token.length; ++index) {
        if (![allowed characterIsMember:[token characterAtIndex:index]]) return NO;
    }
    return YES;
}

static int MosaicFastInputOpenTextSessionDirectory(void) {
    int textFD = MosaicFastInputOpenTransportDirectory("input-text", NO);
    if (textFD < 0) return -1;
    NSString* guestKey = MosaicMenuSafeGuestKey();
    int sessionFD = guestKey.length > 0
        ? MosaicFastInputOpenDirectoryAt(textFD, guestKey.UTF8String) : -1;
    close(textFD);
    return sessionFD;
}

static NSString* MosaicFastInputReadTextSidecar(const MosaicInputRingRecord* record) {
    if (record == NULL || record->character_length == 0 ||
        record->character_length > MOSAIC_INPUT_RING_CHARACTER_BYTES) {
        return @"";
    }

    NSString* token = [[NSString alloc] initWithBytes:record->characters
                                               length:(NSUInteger)record->character_length
                                             encoding:NSUTF8StringEncoding];
    if (!MosaicFastInputSidecarTokenIsSafe(token)) {
        fprintf(stderr, "[MosaicInput] rejected invalid text-sidecar token\n");
        return @"";
    }

    int sessionFD = MosaicFastInputOpenTextSessionDirectory();
    if (sessionFD < 0) {
        fprintf(stderr, "[MosaicInput] ordered text-sidecar directory unavailable\n");
        return @"";
    }
    NSString* filename = [token stringByAppendingString:@".utf8"];
    int fd = openat(sessionFD, filename.UTF8String,
                    O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        close(sessionFD);
        fprintf(stderr, "[MosaicInput] ordered text sidecar missing\n");
        return @"";
    }

    struct stat attributes;
    if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
        attributes.st_size <= 0 ||
        (uint64_t)attributes.st_size > (uint64_t)kMosaicFastInputTextSidecarMaximumBytes) {
        close(fd);
        unlinkat(sessionFD, filename.UTF8String, 0);
        close(sessionFD);
        fprintf(stderr, "[MosaicInput] rejected invalid text-sidecar file\n");
        return @"";
    }

    const NSUInteger length = (NSUInteger)attributes.st_size;
    NSMutableData* data = [NSMutableData dataWithLength:length];
    uint8_t* bytes = (uint8_t*)data.mutableBytes;
    NSUInteger offset = 0;
    while (offset < length) {
        ssize_t count = read(fd, bytes + offset, length - offset);
        if (count <= 0) break;
        offset += (NSUInteger)count;
    }
    close(fd);
    // The token is single-use and session-scoped. Remove it after the read even
    // if decoding fails so a malformed payload cannot accumulate indefinitely.
    unlinkat(sessionFD, filename.UTF8String, 0);
    close(sessionFD);
    if (offset != length) {
        fprintf(stderr, "[MosaicInput] truncated text-sidecar read\n");
        return @"";
    }

    NSString* value = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (value == nil) {
        fprintf(stderr, "[MosaicInput] invalid UTF-8 in text sidecar\n");
        return @"";
    }
    return value;
}

static NSString* MosaicFastInputCharacters(const MosaicInputRingRecord* record) {
    if (record == NULL || record->character_length == 0) return @"";
    if ((record->flags & MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR) != 0) {
        return MosaicFastInputReadTextSidecar(record);
    }
    const NSUInteger byteLength = MIN((NSUInteger)record->character_length,
                                      (NSUInteger)MOSAIC_INPUT_RING_CHARACTER_BYTES);
    NSString* value = [[NSString alloc] initWithBytes:record->characters
                                               length:byteLength
                                             encoding:NSUTF8StringEncoding];
    return value ?: @"";
}

static void MosaicFastInputDispatchRecord(const MosaicInputRingRecord* record) {
    if (record == NULL || MosaicEventView == nil ||
        !isfinite(record->x) || !isfinite(record->y) ||
        !isfinite(record->delta_x) || !isfinite(record->delta_y)) {
        return;
    }

    id eventView = (id)MosaicEventView;
    if (![eventView respondsToSelector:@selector(bounds)]) return;
    CGRect viewBounds = ((CGRect (*)(id, SEL))objc_msgSend)(eventView, @selector(bounds));
    const double width = MAX(1.0, viewBounds.size.width);
    const double height = MAX(1.0, viewBounds.size.height);
    const double maxX = nextafter(width, 0.0);
    const double maxY = nextafter(height, 0.0);
    const double x = MIN(MAX(record->x, 0.0), maxX);
    const double y = MIN(MAX(record->y, 0.0), maxY);
    const CGPoint location = CGPointMake((CGFloat)x, (CGFloat)(height - y));

    NSEventType eventType = NSEventTypeApplicationDefined;
    SEL selector = NULL;
    switch (record->kind) {
        case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN:
            eventType = record->button == 1 ? NSEventTypeRightMouseDown :
                        record->button == 2 ? NSEventTypeOtherMouseDown : NSEventTypeLeftMouseDown;
            selector = record->button == 1 ? @selector(rightMouseDown:) :
                       record->button == 2 ? @selector(otherMouseDown:) : @selector(mouseDown:);
            break;
        case MOSAIC_INPUT_RING_KIND_MOUSE_UP:
            eventType = record->button == 1 ? NSEventTypeRightMouseUp :
                        record->button == 2 ? NSEventTypeOtherMouseUp : NSEventTypeLeftMouseUp;
            selector = record->button == 1 ? @selector(rightMouseUp:) :
                       record->button == 2 ? @selector(otherMouseUp:) : @selector(mouseUp:);
            break;
        case MOSAIC_INPUT_RING_KIND_MOUSE_MOVE:
            if ((record->buttons & 2u) != 0) {
                eventType = NSEventTypeRightMouseDragged;
                selector = @selector(rightMouseDragged:);
            } else if ((record->buttons & 4u) != 0) {
                eventType = NSEventTypeOtherMouseDragged;
                selector = @selector(otherMouseDragged:);
            } else if (record->buttons != 0) {
                eventType = NSEventTypeLeftMouseDragged;
                selector = @selector(mouseDragged:);
            } else {
                eventType = NSEventTypeMouseMoved;
                selector = @selector(mouseMoved:);
            }
            break;
        case MOSAIC_INPUT_RING_KIND_SCROLL:
            eventType = NSEventTypeScrollWheel;
            selector = @selector(scrollWheel:);
            break;
        case MOSAIC_INPUT_RING_KIND_KEY_DOWN:
            eventType = NSEventTypeKeyDown;
            selector = @selector(keyDown:);
            break;
        case MOSAIC_INPUT_RING_KIND_KEY_UP:
            eventType = NSEventTypeKeyUp;
            selector = @selector(keyUp:);
            break;
        case MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED:
            eventType = NSEventTypeFlagsChanged;
            selector = @selector(flagsChanged:);
            break;
        default:
            return;
    }
    if (selector == NULL || ![eventView respondsToSelector:selector]) return;

    NSString* characters =
        (record->kind == MOSAIC_INPUT_RING_KIND_KEY_DOWN ||
         record->kind == MOSAIC_INPUT_RING_KIND_KEY_UP ||
         record->kind == MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED)
        ? MosaicFastInputCharacters(record) : @"";
    NSEvent* event = [NSEvent mosaicEventWithType:eventType
                                          location:location
                                    modifierFlags:(NSUInteger)record->modifiers
                                      buttonNumber:(NSInteger)record->button
                                   scrollingDeltaX:record->delta_x
                                   scrollingDeltaY:record->delta_y
                                          keyCode:(NSUInteger)record->key_code
                                       characters:characters
                            charactersIgnoringModifiers:characters
                                          isRepeat:record->is_repeat != 0];
    typedef void (*EventMessage)(id, SEL, id);
    ((EventMessage)objc_msgSend)(eventView, selector, event);
}

static void MosaicFastInputFlushPending(MosaicInputRingRecord* move,
                                        BOOL* hasMove,
                                        MosaicInputRingRecord* scroll,
                                        BOOL* hasScroll) {
    if (*hasMove) {
        MosaicFastInputDispatchRecord(move);
        *hasMove = NO;
    }
    if (*hasScroll) {
        MosaicFastInputDispatchRecord(scroll);
        *hasScroll = NO;
    }
}

static NSUInteger MosaicFastInputDrain(void) {
    if (MosaicFastInputRing == NULL || !mosaic_input_ring_is_valid(MosaicFastInputRing)) {
        return 0;
    }

    NSUInteger consumed = 0;
    @autoreleasepool {
        static const NSUInteger kMaximumRecordsPerTick = 256;
        MosaicInputRingRecord pendingMove = {0};
        MosaicInputRingRecord pendingScroll = {0};
        BOOL hasMove = NO;
        BOOL hasScroll = NO;

        for (NSUInteger index = 0; index < kMaximumRecordsPerTick; ++index) {
            MosaicInputRingRecord record = {0};
            if (!mosaic_input_ring_pop(MosaicFastInputRing, &record)) break;
            consumed += 1;

            if (record.kind == MOSAIC_INPUT_RING_KIND_MOUSE_MOVE) {
                if (hasScroll) {
                    MosaicFastInputDispatchRecord(&pendingScroll);
                    hasScroll = NO;
                }
                if (!hasMove || pendingMove.buttons == record.buttons) {
                    pendingMove = record;
                    hasMove = YES;
                } else {
                    MosaicFastInputDispatchRecord(&pendingMove);
                    pendingMove = record;
                    hasMove = YES;
                }
                continue;
            }

            if (record.kind == MOSAIC_INPUT_RING_KIND_SCROLL) {
                if (hasMove) {
                    MosaicFastInputDispatchRecord(&pendingMove);
                    hasMove = NO;
                }
                if (hasScroll && pendingScroll.modifiers == record.modifiers) {
                    pendingScroll.x = record.x;
                    pendingScroll.y = record.y;
                    pendingScroll.delta_x += record.delta_x;
                    pendingScroll.delta_y += record.delta_y;
                    pendingScroll.sequence = record.sequence;
                } else {
                    if (hasScroll) MosaicFastInputDispatchRecord(&pendingScroll);
                    pendingScroll = record;
                    hasScroll = YES;
                }
                continue;
            }

            MosaicFastInputFlushPending(&pendingMove, &hasMove, &pendingScroll, &hasScroll);
            MosaicFastInputDispatchRecord(&record);
        }
        MosaicFastInputFlushPending(&pendingMove, &hasMove, &pendingScroll, &hasScroll);
    }
    return consumed;
}

static void MosaicFastInputInstallTimer(NSTimeInterval interval);

static void MosaicFastInputTick(void) {
    const NSUInteger consumed = MosaicFastInputDrain();
    if (consumed > 0 || mosaic_input_ring_pending(MosaicFastInputRing) > 0) {
        MosaicFastInputEmptyTicks = 0;
        if (MosaicFastInputUsingIdleRate) {
            MosaicFastInputUsingIdleRate = NO;
            MosaicFastInputInstallTimer(kMosaicFastInputActiveInterval);
        }
        return;
    }

    if (MosaicFastInputEmptyTicks < NSUIntegerMax) MosaicFastInputEmptyTicks += 1;
    if (!MosaicFastInputUsingIdleRate &&
        MosaicFastInputEmptyTicks >= kMosaicFastInputTicksBeforeIdle) {
        MosaicFastInputUsingIdleRate = YES;
        MosaicFastInputInstallTimer(kMosaicFastInputIdleInterval);
    }
}

static void MosaicFastInputInstallTimer(NSTimeInterval interval) {
    [MosaicFastInputTimer invalidate];
    MosaicFastInputTimer = [NSTimer timerWithTimeInterval:interval
                                                  repeats:YES
                                                    block:^(__unused NSTimer* timer) {
        MosaicFastInputTick();
    }];
    // Give Core Foundation meaningful coalescing room in idle mode. During
    // active pointer input tolerance remains tiny so drag/scroll latency stays
    // equivalent to the previous fixed 120 Hz loop.
    MosaicFastInputTimer.tolerance = MosaicFastInputUsingIdleRate
        ? interval * 0.35 : interval * 0.05;
    [NSRunLoop.mainRunLoop addTimer:MosaicFastInputTimer forMode:NSRunLoopCommonModes];
}

static void MosaicFastInputStartTimer(void) {
    if (MosaicFastInputTimer != nil && MosaicFastInputTimer.isValid) return;
    MosaicFastInputUsingIdleRate = NO;
    MosaicFastInputEmptyTicks = 0;
    MosaicFastInputInstallTimer(kMosaicFastInputActiveInterval);
    if (!MosaicFastInputLogged) {
        MosaicFastInputLogged = YES;
        fprintf(stderr, "[MosaicInput] mmap fast-input ring attached (adaptive 120/30 Hz drain)\n");
        fflush(stderr);
    }
}

static void MosaicFastInputStopDirectoryWatcher(void) {
    if (MosaicFastInputDirectorySource != nil) {
        dispatch_source_cancel(MosaicFastInputDirectorySource);
        MosaicFastInputDirectorySource = nil;
    }
}

static BOOL MosaicFastInputFinishAttachIfReady(void) {
    if (!MosaicFastInputTryMap()) return NO;
    MosaicFastInputStopDirectoryWatcher();
    MosaicFastInputStartTimer();
    return YES;
}

static void MosaicFastInputScheduleRetry(void) {
    if (MosaicFastInputRetryScheduled || MosaicFastInputRing != NULL) return;
    MosaicFastInputRetryScheduled = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
        MosaicFastInputRetryScheduled = NO;
        MosaicFastInputFinishAttachIfReady();
    });
}

static void MosaicFastInputAttachOrWatch(void) {
    if (MosaicFastInputFinishAttachIfReady()) return;
    if (MosaicFastInputDirectorySource != nil) return;

    // The guest may arrive before the host's first input sample. Create only
    // the directory hierarchy, through no-follow directory FDs, then watch that
    // already-open descriptor for ring creation/replacement.
    int directoryFD = MosaicFastInputOpenTransportDirectory("input", YES);
    if (directoryFD < 0) return;

    dispatch_source_t source = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_VNODE,
        (uintptr_t)directoryFD,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_ATTRIB |
            DISPATCH_VNODE_RENAME | DISPATCH_VNODE_DELETE,
        dispatch_get_main_queue());
    if (source == nil) {
        close(directoryFD);
        return;
    }
    MosaicFastInputDirectorySource = source;
    dispatch_source_set_event_handler(source, ^{
        if (!MosaicFastInputFinishAttachIfReady()) {
            // ftruncate can wake the directory source just before the producer
            // publishes the ring magic/version. Retry once after initialization
            // without turning missing-input idle time into polling.
            MosaicFastInputScheduleRetry();
        }
    });
    dispatch_source_set_cancel_handler(source, ^{
        close(directoryFD);
    });
    dispatch_resume(source);

    // Close the creation-vs-watch race: the ring may have appeared after the
    // first map attempt but before the vnode source became active.
    if (!MosaicFastInputFinishAttachIfReady()) MosaicFastInputScheduleRetry();
}

__attribute__((constructor))
static void MosaicFastInputInitialize(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        MosaicFastInputAttachOrWatch();
    });
}
