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
 * - 2026-08-29: initial mmap consumer, directory wakeup and 120 Hz drain.
 */

#include "../../../../core/include/mosaic/core/InputRing.h"

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Defined later in MosaicAppKitInput.m. Keeping the JSON/control parser and the
// binary transport on one event dispatcher prevents semantic drift between
// the two paths while the mmap transport is introduced.
static void MosaicSendInputEventToView(NSDictionary* payload);

static MosaicInputRing* MosaicFastInputRing = NULL;
static size_t MosaicFastInputRingLength = 0;
static NSTimer* MosaicFastInputTimer;
static dispatch_source_t MosaicFastInputDirectorySource;
static BOOL MosaicFastInputLogged = NO;

static NSURL* MosaicFastInputDirectoryURL(void) {
    NSURL* container = MosaicRunnerContainerURL();
    return container != nil
        ? [container URLByAppendingPathComponent:@"MosaicRunner/input" isDirectory:YES]
        : nil;
}

static NSURL* MosaicFastInputRingURL(void) {
    NSURL* directory = MosaicFastInputDirectoryURL();
    if (directory == nil) return nil;
    return [[directory URLByAppendingPathComponent:MosaicMenuSafeGuestKey()]
        URLByAppendingPathExtension:@"ring"];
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

    NSURL* ringURL = MosaicFastInputRingURL();
    if (ringURL == nil) return NO;
    int fd = open(ringURL.fileSystemRepresentation, O_RDWR);
    if (fd < 0) return NO;

    struct stat attributes;
    const size_t expected = mosaic_input_ring_bytes();
    if (fstat(fd, &attributes) != 0 || attributes.st_size < 0 ||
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

static NSString* MosaicFastInputKindString(uint32_t kind) {
    switch (kind) {
        case MOSAIC_INPUT_RING_KIND_MOUSE_MOVE: return @"mouseMove";
        case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN: return @"mouseDown";
        case MOSAIC_INPUT_RING_KIND_MOUSE_UP: return @"mouseUp";
        case MOSAIC_INPUT_RING_KIND_SCROLL: return @"scroll";
        case MOSAIC_INPUT_RING_KIND_KEY_DOWN: return @"keyDown";
        case MOSAIC_INPUT_RING_KIND_KEY_UP: return @"keyUp";
        case MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED: return @"flagsChanged";
        default: return nil;
    }
}

static void MosaicFastInputDispatchRecord(const MosaicInputRingRecord* record) {
    if (record == NULL) return;
    NSString* kind = MosaicFastInputKindString(record->kind);
    if (kind.length == 0) return;

    const NSUInteger byteLength = MIN((NSUInteger)record->character_length,
                                      (NSUInteger)MOSAIC_INPUT_RING_CHARACTER_BYTES);
    NSString* characters = byteLength > 0
        ? [[NSString alloc] initWithBytes:record->characters
                                  length:byteLength
                                encoding:NSUTF8StringEncoding]
        : @"";
    if (characters == nil) characters = @"";

    NSDictionary* payload = @{
        @"kind": kind,
        @"x": @(record->x),
        @"y": @(record->y),
        @"deltaX": @(record->delta_x),
        @"deltaY": @(record->delta_y),
        @"buttons": @(record->buttons),
        @"button": @(record->button),
        @"modifiers": @(record->modifiers),
        @"keyCode": @(record->key_code),
        @"characters": characters,
        @"charactersIgnoringModifiers": characters,
        @"repeat": @(record->is_repeat != 0),
        @"seq": @(record->sequence),
    };
    MosaicSendInputEventToView(payload);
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

static void MosaicFastInputDrain(void) {
    if (MosaicFastInputRing == NULL || !mosaic_input_ring_is_valid(MosaicFastInputRing)) {
        return;
    }

    static const NSUInteger kMaximumRecordsPerTick = 256;
    MosaicInputRingRecord pendingMove = {};
    MosaicInputRingRecord pendingScroll = {};
    BOOL hasMove = NO;
    BOOL hasScroll = NO;

    for (NSUInteger index = 0; index < kMaximumRecordsPerTick; ++index) {
        MosaicInputRingRecord record = {};
        if (!mosaic_input_ring_pop(MosaicFastInputRing, &record)) break;

        if (record.kind == MOSAIC_INPUT_RING_KIND_MOUSE_MOVE) {
            if (hasScroll) {
                MosaicFastInputDispatchRecord(&pendingScroll);
                hasScroll = NO;
            }
            // Consecutive pointer samples with the same button state describe
            // one trajectory; only the newest point is observable by AppKit.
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

static void MosaicFastInputStartTimer(void) {
    if (MosaicFastInputTimer != nil) return;
    MosaicFastInputTimer = [NSTimer timerWithTimeInterval:(1.0 / 120.0)
                                                  repeats:YES
                                                    block:^(__unused NSTimer* timer) {
        MosaicFastInputDrain();
    }];
    [NSRunLoop.mainRunLoop addTimer:MosaicFastInputTimer forMode:NSRunLoopCommonModes];
    if (!MosaicFastInputLogged) {
        MosaicFastInputLogged = YES;
        fprintf(stderr, "[MosaicInput] mmap fast-input ring attached (120 Hz drain)\n");
        fflush(stderr);
    }
}

static void MosaicFastInputStopDirectoryWatcher(void) {
    if (MosaicFastInputDirectorySource != nil) {
        dispatch_source_cancel(MosaicFastInputDirectorySource);
        MosaicFastInputDirectorySource = nil;
    }
}

static void MosaicFastInputAttachOrWatch(void) {
    NSCAssert(NSThread.isMainThread, @"fast input transport must attach on the guest main thread");
    if (MosaicFastInputTryMap()) {
        MosaicFastInputStopDirectoryWatcher();
        MosaicFastInputStartTimer();
        return;
    }
    if (MosaicFastInputDirectorySource != nil) return;

    NSURL* directory = MosaicFastInputDirectoryURL();
    if (directory == nil) return;
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES attributes:nil error:nil];
    int directoryFD = open(directory.fileSystemRepresentation, O_EVTONLY);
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
        if (MosaicFastInputTryMap()) {
            MosaicFastInputStopDirectoryWatcher();
            MosaicFastInputStartTimer();
        }
    });
    dispatch_source_set_cancel_handler(source, ^{
        close(directoryFD);
    });
    dispatch_resume(source);

    // Close the creation-vs-watch race: the ring may have appeared after the
    // first map attempt but before the vnode source became active.
    if (MosaicFastInputTryMap()) {
        MosaicFastInputStopDirectoryWatcher();
        MosaicFastInputStartTimer();
    }
}

__attribute__((constructor))
static void MosaicFastInputInitialize(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        MosaicFastInputAttachOrWatch();
    });
}
