/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent mmap producer for high-frequency guest input events.
 * Changelog:
 * - 2026-08-29: preserve oversized UTF-8 text through the lossless JSON fallback.
 * - 2026-08-29: distinguish ring backpressure from transport unavailability.
 * - 2026-08-29: route the public input entry point through fast-path/fallback dispatch.
 * - 2026-08-29: initial bounded SPSC producer with JSON fallback semantics.
 */
#import "MosaicInputTransport.h"
#import "MosaicLaunch.h"

#include <mosaic/core/InputRing.h>

#import <os/lock.h>

#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static NSString* const kMosaicInputRingDirectory = @"MosaicRunner/input";
// This follows the current legacy runner transport. When runner-slot leases
// become end-to-end, the caller-visible input key will resolve its lease group
// instead of using this shared compatibility namespace.
static NSString* const kMosaicLegacyRunnerAppGroup = @"group.dev.mosaic.shared";
static const NSUInteger kMosaicInputRingMappingCacheLimit = 8;

// MosaicLaunch.mm is compiled with its legacy JSON writer symbol renamed to
// this internal entry point. The public symbol below remains the only call
// surface for UI code and decides between the binary hot path and JSON control
// plane without duplicating routing policy across presenters.
FOUNDATION_EXPORT BOOL MOSAICSendGuestInputEventLegacy(
    NSString* inputKey, NSDictionary<NSString*, id>* event);

@interface MOSAICInputRingMapping : NSObject
@property(nonatomic, assign) int fd;
@property(nonatomic, assign) MosaicInputRing* ring;
@property(nonatomic, assign) size_t length;
@end

@implementation MOSAICInputRingMapping
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _fd = -1;
        _ring = NULL;
        _length = 0;
    }
    return self;
}
- (void)dealloc {
    if (_ring != NULL && _length > 0) {
        munmap(_ring, _length);
        _ring = NULL;
    }
    if (_fd >= 0) {
        close(_fd);
        _fd = -1;
    }
}
@end

static os_unfair_lock MosaicInputRingLock = OS_UNFAIR_LOCK_INIT;
static NSMutableDictionary<NSString*, MOSAICInputRingMapping*>* MosaicInputRingMappings;

static NSString* MosaicSafeFastInputKey(NSString* inputKey) {
    if (inputKey.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    for (NSUInteger index = 0; index < inputKey.length; ++index) {
        if (![allowed characterIsMember:[inputKey characterAtIndex:index]]) return nil;
    }
    return inputKey;
}

static uint32_t MosaicFastInputKind(NSString* kind) {
    if ([kind isEqualToString:@"mouseMove"]) return MOSAIC_INPUT_RING_KIND_MOUSE_MOVE;
    if ([kind isEqualToString:@"mouseDown"]) return MOSAIC_INPUT_RING_KIND_MOUSE_DOWN;
    if ([kind isEqualToString:@"mouseUp"]) return MOSAIC_INPUT_RING_KIND_MOUSE_UP;
    if ([kind isEqualToString:@"scroll"]) return MOSAIC_INPUT_RING_KIND_SCROLL;
    if ([kind isEqualToString:@"keyDown"]) return MOSAIC_INPUT_RING_KIND_KEY_DOWN;
    if ([kind isEqualToString:@"keyUp"]) return MOSAIC_INPUT_RING_KIND_KEY_UP;
    if ([kind isEqualToString:@"flagsChanged"]) return MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED;
    return MOSAIC_INPUT_RING_KIND_INVALID;
}

static MOSAICInputRingMapping* MosaicCreateFastInputMapping(NSString* appGroupIdentifier,
                                                            NSString* safeKey) {
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) return nil;

    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:kMosaicInputRingDirectory
                                                    isDirectory:YES];
    NSError* directoryError = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:directoryURL
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:&directoryError]) {
        NSLog(@"[MosaicInput] ring directory unavailable: %@", directoryError.localizedDescription);
        return nil;
    }

    NSURL* ringURL = [[directoryURL URLByAppendingPathComponent:safeKey]
        URLByAppendingPathExtension:@"ring"];
    int fd = open(ringURL.fileSystemRepresentation, O_RDWR | O_CREAT, 0600);
    if (fd < 0) return nil;

    const size_t length = mosaic_input_ring_bytes();
    struct stat attributes;
    if (fstat(fd, &attributes) != 0) {
        close(fd);
        return nil;
    }
    if ((uint64_t)attributes.st_size != (uint64_t)length &&
        ftruncate(fd, (off_t)length) != 0) {
        close(fd);
        return nil;
    }

    void* address = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        return nil;
    }

    MosaicInputRing* ring = (MosaicInputRing*)address;
    if (!mosaic_input_ring_is_valid(ring)) {
        mosaic_input_ring_initialize(ring);
    }

    MOSAICInputRingMapping* mapping = [MOSAICInputRingMapping new];
    mapping.fd = fd;
    mapping.ring = ring;
    mapping.length = length;
    return mapping;
}

/// Must be called with MosaicInputRingLock held.
static MOSAICInputRingMapping* MosaicFastInputMappingLocked(NSString* appGroupIdentifier,
                                                            NSString* safeKey) {
    if (MosaicInputRingMappings == nil) {
        MosaicInputRingMappings = [NSMutableDictionary dictionary];
    }
    NSString* cacheKey = [NSString stringWithFormat:@"%@/%@", appGroupIdentifier, safeKey];
    MOSAICInputRingMapping* mapping = MosaicInputRingMappings[cacheKey];
    if (mapping != nil && mosaic_input_ring_is_valid(mapping.ring)) return mapping;

    [MosaicInputRingMappings removeObjectForKey:cacheKey];
    mapping = MosaicCreateFastInputMapping(appGroupIdentifier, safeKey);
    if (mapping == nil) return nil;

    if (MosaicInputRingMappings.count >= kMosaicInputRingMappingCacheLimit) {
        NSString* oldestKey = MosaicInputRingMappings.allKeys.firstObject;
        if (oldestKey != nil) [MosaicInputRingMappings removeObjectForKey:oldestKey];
    }
    MosaicInputRingMappings[cacheKey] = mapping;
    return mapping;
}

/// Returns NO when the text cannot be represented losslessly by the fixed
/// record. The public router then uses the JSON control path instead of
/// truncating a paste/IME payload or splitting a UTF-8 sequence.
static BOOL MosaicCopyFastInputCharacters(NSString* characters,
                                          MosaicInputRingRecord* record) {
    if (record == NULL) return NO;
    if (characters.length == 0) return YES;
    NSData* utf8 = [characters dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (utf8 == nil || utf8.length > MOSAIC_INPUT_RING_CHARACTER_BYTES) return NO;
    if (utf8.length == 0) return YES;
    memcpy(record->characters, utf8.bytes, utf8.length);
    record->character_length = (uint32_t)utf8.length;
    return YES;
}

MOSAICFastInputResult MOSAICSendGuestFastInputEvent(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    NSDictionary<NSString*, id>* event) {
    if (appGroupIdentifier.length == 0 || inputKey.length == 0 ||
        ![event isKindOfClass:NSDictionary.class]) {
        return MOSAICFastInputResultUnavailable;
    }

    const uint32_t kind = MosaicFastInputKind(event[@"kind"]);
    if (kind == MOSAIC_INPUT_RING_KIND_INVALID) return MOSAICFastInputResultUnsupported;

    NSString* safeKey = MosaicSafeFastInputKey(inputKey);
    if (safeKey.length == 0) return MOSAICFastInputResultUnavailable;

    MosaicInputRingRecord record = {};
    record.kind = kind;
    record.button = (int32_t)[event[@"button"] integerValue];
    record.buttons = (uint32_t)[event[@"buttons"] unsignedIntegerValue];
    record.modifiers = (uint32_t)[event[@"modifiers"] unsignedIntegerValue];
    record.key_code = (uint32_t)[event[@"keyCode"] unsignedIntegerValue];
    record.is_repeat = [event[@"repeat"] boolValue] ? 1u : 0u;
    record.x = [event[@"x"] doubleValue];
    record.y = [event[@"y"] doubleValue];
    record.delta_x = [event[@"deltaX"] doubleValue];
    record.delta_y = [event[@"deltaY"] doubleValue];
    if (!MosaicCopyFastInputCharacters(event[@"characters"], &record)) {
        return MOSAICFastInputResultUnsupported;
    }

    if (!isfinite(record.x)) record.x = 0.0;
    if (!isfinite(record.y)) record.y = 0.0;
    if (!isfinite(record.delta_x)) record.delta_x = 0.0;
    if (!isfinite(record.delta_y)) record.delta_y = 0.0;

    os_unfair_lock_lock(&MosaicInputRingLock);
    MOSAICInputRingMapping* mapping = MosaicFastInputMappingLocked(appGroupIdentifier, safeKey);
    if (mapping == nil) {
        os_unfair_lock_unlock(&MosaicInputRingLock);
        return MOSAICFastInputResultUnavailable;
    }
    const int sent = mosaic_input_ring_push(mapping.ring, &record);
    os_unfair_lock_unlock(&MosaicInputRingLock);

    if (sent) return MOSAICFastInputResultSent;
    if (mosaic_input_ring_kind_is_coalescible(kind)) {
        return MOSAICFastInputResultDroppedCoalescible;
    }
    return MOSAICFastInputResultUnavailable;
}

BOOL MOSAICSendGuestInputEvent(NSString* inputKey,
                               NSDictionary<NSString*, id>* event) {
    MOSAICFastInputResult fast = MOSAICSendGuestFastInputEvent(
        kMosaicLegacyRunnerAppGroup, inputKey, event);
    if (fast == MOSAICFastInputResultSent ||
        fast == MOSAICFastInputResultDroppedCoalescible) {
        return YES;
    }
    return MOSAICSendGuestInputEventLegacy(inputKey, event);
}
