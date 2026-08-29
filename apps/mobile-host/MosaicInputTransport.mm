/*
 * Mosaic — mobile guest input transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent mmap producer and typed routing for high-frequency guest input.
 * Changelog:
 * - 2026-08-29: use no-follow openat directory walks for ordered text sidecars.
 * - 2026-08-29: harden stale-ring migration without recreating genuinely new mappings.
 * - 2026-08-29: recreate stale ring inodes so ABI upgrades wake guest attach watchers.
 * - 2026-08-29: preserve FIFO ordering for large text with bounded ring-referenced sidecars.
 * - 2026-08-29: make attached-ring lookup allocation-free on pointer/scroll hot paths.
 * - 2026-08-29: remove NSDictionary from typed pointer/scroll/key hot paths.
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
static const NSUInteger kMosaicInputTextSidecarMaximumBytes = 1024 * 1024;
// This follows the current legacy runner transport. When runner-slot leases
// become end-to-end, the caller-visible input key will resolve its lease group
// instead of using this shared compatibility namespace.
static NSString* const kMosaicLegacyRunnerAppGroup = @"group.dev.mosaic.shared";
static const NSUInteger kMosaicInputRingMappingCacheLimit = 8;

// MosaicLaunch.mm is compiled with its legacy JSON writer symbol renamed to
// this internal entry point. The public symbols below own data/control routing.
FOUNDATION_EXPORT BOOL MOSAICSendGuestInputEventLegacy(
    NSString* inputKey, NSDictionary<NSString*, id>* event);

static_assert((uint32_t)MOSAICGuestInputKindMouseMove ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_MOUSE_MOVE);
static_assert((uint32_t)MOSAICGuestInputKindMouseDown ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_MOUSE_DOWN);
static_assert((uint32_t)MOSAICGuestInputKindMouseUp ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_MOUSE_UP);
static_assert((uint32_t)MOSAICGuestInputKindScroll ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_SCROLL);
static_assert((uint32_t)MOSAICGuestInputKindKeyDown ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_KEY_DOWN);
static_assert((uint32_t)MOSAICGuestInputKindKeyUp ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_KEY_UP);
static_assert((uint32_t)MOSAICGuestInputKindFlagsChanged ==
              (uint32_t)MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED);

@interface MOSAICInputRingMapping : NSObject
@property(nonatomic, copy) NSString* appGroupIdentifier;
@property(nonatomic, copy) NSString* inputKey;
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
static NSMutableArray<MOSAICInputRingMapping*>* MosaicInputRingMappings;

static NSString* MosaicSafeFastInputKey(NSString* inputKey) {
    if (inputKey.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    for (NSUInteger index = 0; index < inputKey.length; ++index) {
        if (![allowed characterIsMember:[inputKey characterAtIndex:index]]) return nil;
    }
    return inputKey;
}

static uint32_t MosaicValidatedInputKind(uint32_t kind) {
    switch (kind) {
        case MOSAICGuestInputKindMouseMove:
        case MOSAICGuestInputKindMouseDown:
        case MOSAICGuestInputKindMouseUp:
        case MOSAICGuestInputKindScroll:
        case MOSAICGuestInputKindKeyDown:
        case MOSAICGuestInputKindKeyUp:
        case MOSAICGuestInputKindFlagsChanged:
            return kind;
        default:
            return MOSAICGuestInputKindInvalid;
    }
}

static NSString* MosaicInputKindString(uint32_t kind) {
    switch (kind) {
        case MOSAICGuestInputKindMouseMove: return @"mouseMove";
        case MOSAICGuestInputKindMouseDown: return @"mouseDown";
        case MOSAICGuestInputKindMouseUp: return @"mouseUp";
        case MOSAICGuestInputKindScroll: return @"scroll";
        case MOSAICGuestInputKindKeyDown: return @"keyDown";
        case MOSAICGuestInputKindKeyUp: return @"keyUp";
        case MOSAICGuestInputKindFlagsChanged: return @"flagsChanged";
        default: return nil;
    }
}

static uint32_t MosaicInputKindFromString(NSString* kind) {
    if (![kind isKindOfClass:NSString.class]) return MOSAICGuestInputKindInvalid;
    if ([kind isEqualToString:@"mouseMove"]) return MOSAICGuestInputKindMouseMove;
    if ([kind isEqualToString:@"mouseDown"]) return MOSAICGuestInputKindMouseDown;
    if ([kind isEqualToString:@"mouseUp"]) return MOSAICGuestInputKindMouseUp;
    if ([kind isEqualToString:@"scroll"]) return MOSAICGuestInputKindScroll;
    if ([kind isEqualToString:@"keyDown"]) return MOSAICGuestInputKindKeyDown;
    if ([kind isEqualToString:@"keyUp"]) return MOSAICGuestInputKindKeyUp;
    if ([kind isEqualToString:@"flagsChanged"]) return MOSAICGuestInputKindFlagsChanged;
    return MOSAICGuestInputKindInvalid;
}

static BOOL MosaicCreateFreshRingFile(NSURL* ringURL, size_t length,
                                      int* outputFD, MosaicInputRing** outputRing) {
    if (ringURL == nil || outputFD == NULL || outputRing == NULL) return NO;
    int fd = open(ringURL.fileSystemRepresentation,
                  O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0 || ftruncate(fd, (off_t)length) != 0) {
        if (fd >= 0) {
            close(fd);
            unlink(ringURL.fileSystemRepresentation);
        }
        return NO;
    }
    void* address = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        unlink(ringURL.fileSystemRepresentation);
        return NO;
    }
    MosaicInputRing* ring = (MosaicInputRing*)address;
    mosaic_input_ring_initialize(ring);
    *outputFD = fd;
    *outputRing = ring;
    return YES;
}

static BOOL MosaicPrepareRingFileDescriptor(NSURL* ringURL, int* outputFD,
                                            MosaicInputRing** outputRing) {
    if (ringURL == nil || outputFD == NULL || outputRing == NULL) return NO;
    const size_t length = mosaic_input_ring_bytes();
    int fd = open(ringURL.fileSystemRepresentation, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return NO;

    struct stat attributes;
    if (fstat(fd, &attributes) != 0 || attributes.st_size < 0) {
        close(fd);
        return NO;
    }
    const BOOL hadExpectedSize = (uint64_t)attributes.st_size == (uint64_t)length;
    if (!hadExpectedSize && ftruncate(fd, (off_t)length) != 0) {
        close(fd);
        return NO;
    }

    void* address = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        return NO;
    }

    MosaicInputRing* ring = (MosaicInputRing*)address;
    if (!mosaic_input_ring_is_valid(ring)) {
        if (!hadExpectedSize) {
            // New or previously truncated files have no valid prior ABI. They
            // can be initialized in place; the existing attach retry closes the
            // tiny create-vs-metadata publication race.
            mosaic_input_ring_initialize(ring);
        } else {
            // A same-sized but incompatible ring is from an older ABI. Change
            // inode rather than only mmap bytes: a guest may already be waiting
            // after rejecting that version and directory namespace replacement
            // gives it an observable wakeup while also discarding stale state.
            munmap(address, length);
            close(fd);
            if (unlink(ringURL.fileSystemRepresentation) != 0) return NO;
            return MosaicCreateFreshRingFile(ringURL, length, outputFD, outputRing);
        }
    }

    *outputFD = fd;
    *outputRing = ring;
    return YES;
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
    int fd = -1;
    MosaicInputRing* ring = NULL;
    if (!MosaicPrepareRingFileDescriptor(ringURL, &fd, &ring)) return nil;

    MOSAICInputRingMapping* mapping = [MOSAICInputRingMapping new];
    mapping.appGroupIdentifier = appGroupIdentifier;
    mapping.inputKey = safeKey;
    mapping.fd = fd;
    mapping.ring = ring;
    mapping.length = mosaic_input_ring_bytes();
    return mapping;
}

static BOOL MosaicMappingMatches(MOSAICInputRingMapping* mapping,
                                 NSString* appGroupIdentifier,
                                 NSString* inputKey) {
    if (mapping == nil || !mosaic_input_ring_is_valid(mapping.ring)) return NO;
    BOOL groupMatches = mapping.appGroupIdentifier == appGroupIdentifier ||
        [mapping.appGroupIdentifier isEqualToString:appGroupIdentifier];
    if (!groupMatches) return NO;
    return mapping.inputKey == inputKey || [mapping.inputKey isEqualToString:inputKey];
}

/// Must be called with MosaicInputRingLock held. The common attached-ring path
/// performs no string construction and no container growth: it scans at most
/// eight retained session mappings and returns the existing mmap directly.
static MOSAICInputRingMapping* MosaicFastInputMappingLocked(NSString* appGroupIdentifier,
                                                            NSString* inputKey) {
    if (MosaicInputRingMappings == nil) {
        MosaicInputRingMappings = [NSMutableArray arrayWithCapacity:kMosaicInputRingMappingCacheLimit];
    }
    for (NSUInteger index = 0; index < MosaicInputRingMappings.count; ++index) {
        MOSAICInputRingMapping* mapping = MosaicInputRingMappings[index];
        if (MosaicMappingMatches(mapping, appGroupIdentifier, inputKey)) return mapping;
    }

    NSString* safeKey = MosaicSafeFastInputKey(inputKey);
    if (safeKey.length == 0) return nil;
    MOSAICInputRingMapping* mapping = MosaicCreateFastInputMapping(appGroupIdentifier, safeKey);
    if (mapping == nil) return nil;

    if (MosaicInputRingMappings.count >= kMosaicInputRingMappingCacheLimit) {
        [MosaicInputRingMappings removeObjectAtIndex:0];
    }
    [MosaicInputRingMappings addObject:mapping];
    return mapping;
}

static BOOL MosaicInputKindCarriesText(uint32_t kind) {
    return kind == MOSAICGuestInputKindKeyDown ||
           kind == MOSAICGuestInputKindKeyUp ||
           kind == MOSAICGuestInputKindFlagsChanged;
}

static NSData* MosaicUTF8InputData(NSString* characters) {
    if (characters.length == 0) return nil;
    return [characters dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
}

static BOOL MosaicCopyInlineInputText(NSData* utf8, MosaicInputRingRecord* record) {
    if (record == NULL) return NO;
    if (utf8.length == 0) return YES;
    if (utf8.length > MOSAIC_INPUT_RING_CHARACTER_BYTES) return NO;
    memcpy(record->characters, utf8.bytes, utf8.length);
    record->character_length = (uint32_t)utf8.length;
    return YES;
}

static int MosaicOpenOrCreateDirectoryAt(int parentFD, const char* name) {
    if (parentFD < 0 || name == NULL || name[0] == '\0') return -1;
    // Ignore mkdirat's result deliberately: an existing real directory is the
    // common case. openat below is authoritative and rejects symlinks/non-dirs.
    (void)mkdirat(parentFD, name, 0700);
    return openat(parentFD, name,
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

static int MosaicOpenInputTextSessionDirectory(NSString* appGroupIdentifier,
                                               NSString* safeInputKey) {
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil || safeInputKey.length == 0) return -1;

    int groupFD = open(groupURL.fileSystemRepresentation,
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groupFD < 0) return -1;
    int runnerFD = MosaicOpenOrCreateDirectoryAt(groupFD, "MosaicRunner");
    close(groupFD);
    if (runnerFD < 0) return -1;
    int textFD = MosaicOpenOrCreateDirectoryAt(runnerFD, "input-text");
    close(runnerFD);
    if (textFD < 0) return -1;
    int sessionFD = MosaicOpenOrCreateDirectoryAt(textFD, safeInputKey.UTF8String);
    close(textFD);
    return sessionFD;
}

/// Creates a session-scoped sidecar and stores its opaque token in `record`.
/// Must be called with MosaicInputRingLock held. Every directory component is
/// traversed through a no-follow directory FD, preventing a guest-controlled
/// symlink from redirecting the host write outside the transport namespace.
/// The file is fully closed before the ring record is published.
static BOOL MosaicWriteInputTextSidecarLocked(NSString* appGroupIdentifier,
                                              NSString* safeInputKey,
                                              NSData* utf8,
                                              MosaicInputRingRecord* record,
                                              int* outputSessionFD,
                                              NSString** outputFilename) {
    if (appGroupIdentifier.length == 0 || safeInputKey.length == 0 ||
        utf8.length <= MOSAIC_INPUT_RING_CHARACTER_BYTES ||
        utf8.length > kMosaicInputTextSidecarMaximumBytes || record == NULL ||
        outputSessionFD == NULL || outputFilename == NULL) {
        return NO;
    }

    int sessionFD = MosaicOpenInputTextSessionDirectory(appGroupIdentifier, safeInputKey);
    if (sessionFD < 0) return NO;

    NSString* token = NSUUID.UUID.UUIDString.lowercaseString;
    NSData* tokenData = [token dataUsingEncoding:NSUTF8StringEncoding];
    if (tokenData.length == 0 || tokenData.length > MOSAIC_INPUT_RING_CHARACTER_BYTES) {
        close(sessionFD);
        return NO;
    }
    NSString* filename = [token stringByAppendingString:@".utf8"];
    int fd = openat(sessionFD, filename.UTF8String,
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        close(sessionFD);
        return NO;
    }

    const uint8_t* bytes = (const uint8_t*)utf8.bytes;
    size_t offset = 0;
    while (offset < utf8.length) {
        ssize_t count = write(fd, bytes + offset, utf8.length - offset);
        if (count <= 0) break;
        offset += (size_t)count;
    }
    const int closeResult = close(fd);
    if (offset != utf8.length || closeResult != 0) {
        unlinkat(sessionFD, filename.UTF8String, 0);
        close(sessionFD);
        return NO;
    }

    memcpy(record->characters, tokenData.bytes, tokenData.length);
    record->character_length = (uint32_t)tokenData.length;
    record->flags |= MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR;
    *outputSessionFD = sessionFD;
    *outputFilename = filename;
    return YES;
}

static MOSAICGuestInputEvent MosaicSanitizeTypedEvent(const MOSAICGuestInputEvent* input) {
    MOSAICGuestInputEvent event = *input;
    event.kind = MosaicValidatedInputKind(event.kind);
    if (!isfinite(event.x)) event.x = 0.0;
    if (!isfinite(event.y)) event.y = 0.0;
    if (!isfinite(event.deltaX)) event.deltaX = 0.0;
    if (!isfinite(event.deltaY)) event.deltaY = 0.0;
    event.isRepeat = event.isRepeat != 0 ? 1u : 0u;
    event.reserved[0] = 0;
    event.reserved[1] = 0;
    event.reserved[2] = 0;
    return event;
}

MOSAICFastInputResult MOSAICSendGuestFastInputRecord(
    NSString* appGroupIdentifier,
    NSString* inputKey,
    const MOSAICGuestInputEvent* event,
    NSString* characters) {
    if (appGroupIdentifier.length == 0 || inputKey.length == 0 || event == NULL) {
        return MOSAICFastInputResultUnavailable;
    }

    MOSAICGuestInputEvent normalized = MosaicSanitizeTypedEvent(event);
    if (normalized.kind == MOSAICGuestInputKindInvalid) {
        return MOSAICFastInputResultUnsupported;
    }

    NSString* text = characters ?: @"";
    NSData* utf8 = MosaicInputKindCarriesText(normalized.kind) ? MosaicUTF8InputData(text) : nil;
    if (text.length > 0 && utf8 == nil) return MOSAICFastInputResultUnsupported;
    if (utf8.length > kMosaicInputTextSidecarMaximumBytes) {
        return MOSAICFastInputResultUnsupported;
    }

    MosaicInputRingRecord record = {};
    record.kind = normalized.kind;
    record.button = normalized.button;
    record.buttons = normalized.buttons;
    record.modifiers = normalized.modifiers;
    record.key_code = normalized.keyCode;
    record.is_repeat = normalized.isRepeat;
    record.x = normalized.x;
    record.y = normalized.y;
    record.delta_x = normalized.deltaX;
    record.delta_y = normalized.deltaY;

    os_unfair_lock_lock(&MosaicInputRingLock);
    MOSAICInputRingMapping* mapping = MosaicFastInputMappingLocked(appGroupIdentifier, inputKey);
    if (mapping == nil) {
        os_unfair_lock_unlock(&MosaicInputRingLock);
        return MOSAICFastInputResultUnavailable;
    }

    int sidecarDirectoryFD = -1;
    NSString* sidecarFilename = nil;
    if (utf8.length <= MOSAIC_INPUT_RING_CHARACTER_BYTES) {
        if (!MosaicCopyInlineInputText(utf8, &record)) {
            os_unfair_lock_unlock(&MosaicInputRingLock);
            return MOSAICFastInputResultUnsupported;
        }
    } else if (!MosaicWriteInputTextSidecarLocked(
                   mapping.appGroupIdentifier, mapping.inputKey, utf8, &record,
                   &sidecarDirectoryFD, &sidecarFilename)) {
        os_unfair_lock_unlock(&MosaicInputRingLock);
        return MOSAICFastInputResultUnavailable;
    }

    const int sent = mosaic_input_ring_push(mapping.ring, &record);
    if (sidecarDirectoryFD >= 0) {
        if (!sent && sidecarFilename.length > 0) {
            unlinkat(sidecarDirectoryFD, sidecarFilename.UTF8String, 0);
        }
        close(sidecarDirectoryFD);
    }
    os_unfair_lock_unlock(&MosaicInputRingLock);

    if (sent) return MOSAICFastInputResultSent;
    if (mosaic_input_ring_kind_is_coalescible(normalized.kind)) {
        return MOSAICFastInputResultDroppedCoalescible;
    }
    return MOSAICFastInputResultUnavailable;
}

static NSDictionary<NSString*, id>* MosaicLegacyPayloadForTypedEvent(
    const MOSAICGuestInputEvent* input,
    NSString* characters) {
    if (input == NULL) return nil;
    MOSAICGuestInputEvent event = MosaicSanitizeTypedEvent(input);
    NSString* kind = MosaicInputKindString(event.kind);
    if (kind.length == 0) return nil;

    switch (event.kind) {
        case MOSAICGuestInputKindMouseMove:
        case MOSAICGuestInputKindMouseDown:
        case MOSAICGuestInputKindMouseUp:
            return @{
                @"kind": kind,
                @"x": @(event.x),
                @"y": @(event.y),
                @"buttons": @(event.buttons),
                @"button": @(event.button),
                @"modifiers": @(event.modifiers),
            };
        case MOSAICGuestInputKindScroll:
            return @{
                @"kind": kind,
                @"x": @(event.x),
                @"y": @(event.y),
                @"deltaX": @(event.deltaX),
                @"deltaY": @(event.deltaY),
                @"modifiers": @(event.modifiers),
            };
        case MOSAICGuestInputKindKeyDown:
        case MOSAICGuestInputKindKeyUp:
        case MOSAICGuestInputKindFlagsChanged: {
            NSString* legacyText = characters ?: @"";
            return @{
                @"kind": kind,
                @"keyCode": @(event.keyCode),
                @"characters": legacyText,
                @"charactersIgnoringModifiers": legacyText,
                @"modifiers": @(event.modifiers),
                @"repeat": @(event.isRepeat != 0),
            };
        }
        default:
            return nil;
    }
}

BOOL MOSAICSendGuestTypedInputEvent(NSString* inputKey,
                                    const MOSAICGuestInputEvent* event,
                                    NSString* characters) {
    if (inputKey.length == 0 || event == NULL) return NO;
    MOSAICFastInputResult fast = MOSAICSendGuestFastInputRecord(
        kMosaicLegacyRunnerAppGroup, inputKey, event, characters);
    if (fast == MOSAICFastInputResultSent ||
        fast == MOSAICFastInputResultDroppedCoalescible) {
        return YES;
    }

    NSDictionary<NSString*, id>* fallback = MosaicLegacyPayloadForTypedEvent(event, characters);
    return fallback != nil && MOSAICSendGuestInputEventLegacy(inputKey, fallback);
}

static BOOL MosaicTypedEventFromDictionary(NSDictionary<NSString*, id>* payload,
                                           MOSAICGuestInputEvent* output,
                                           NSString** characters) {
    if (![payload isKindOfClass:NSDictionary.class] || output == NULL) return NO;
    uint32_t kind = MosaicInputKindFromString(payload[@"kind"]);
    if (kind == MOSAICGuestInputKindInvalid) return NO;

    NSString* text = [payload[@"characters"] isKindOfClass:NSString.class]
        ? payload[@"characters"] : @"";
    NSString* ignoring = [payload[@"charactersIgnoringModifiers"] isKindOfClass:NSString.class]
        ? payload[@"charactersIgnoringModifiers"] : text;
    // The binary ABI currently carries one text representation. Preserve an
    // unusual caller that intentionally supplies a distinct ignoring-modifiers
    // string by keeping that event entirely on the JSON compatibility path.
    if (![text isEqualToString:ignoring]) return NO;

    MOSAICGuestInputEvent typed = {};
    typed.kind = kind;
    typed.button = (int32_t)[payload[@"button"] integerValue];
    typed.buttons = (uint32_t)[payload[@"buttons"] unsignedIntegerValue];
    typed.modifiers = (uint32_t)[payload[@"modifiers"] unsignedIntegerValue];
    typed.keyCode = (uint32_t)[payload[@"keyCode"] unsignedIntegerValue];
    typed.isRepeat = [payload[@"repeat"] boolValue] ? 1u : 0u;
    typed.x = [payload[@"x"] doubleValue];
    typed.y = [payload[@"y"] doubleValue];
    typed.deltaX = [payload[@"deltaX"] doubleValue];
    typed.deltaY = [payload[@"deltaY"] doubleValue];
    *output = typed;
    if (characters != NULL) *characters = text;
    return YES;
}

BOOL MOSAICSendGuestInputEvent(NSString* inputKey,
                               NSDictionary<NSString*, id>* event) {
    if (inputKey.length == 0 || ![event isKindOfClass:NSDictionary.class]) return NO;

    MOSAICGuestInputEvent typed = {};
    NSString* characters = nil;
    if (MosaicTypedEventFromDictionary(event, &typed, &characters)) {
        MOSAICFastInputResult fast = MOSAICSendGuestFastInputRecord(
            kMosaicLegacyRunnerAppGroup, inputKey, &typed, characters);
        if (fast == MOSAICFastInputResultSent ||
            fast == MOSAICFastInputResultDroppedCoalescible) {
            return YES;
        }
    }
    // Control messages and degraded typed events retain the caller's exact
    // dictionary so rare metadata is never lost during compatibility fallback.
    return MOSAICSendGuestInputEventLegacy(inputKey, event);
}
