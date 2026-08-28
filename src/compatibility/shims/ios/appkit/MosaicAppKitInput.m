/*
 * Mosaic — AppKit input compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: event objects and the append-only host input stream.
 * Changelog:
 * - 2026-08-28 — route host menu snapshots/actions over the existing bounded input stream.
 * - 2026-08-28 — extract input delivery from the AppKit core facade.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static NSUInteger MosaicInputOffset = 0;
static NSMutableData* MosaicInputRemainder;
static BOOL MosaicLoggedInput = NO;
static CGPoint MosaicLastEventLocation = {0.0, 0.0};

static void MosaicLogInputState(const char* message) {
    fprintf(stderr, "[MosaicInput] %s\n", message);
    fflush(stderr);
}

static NSString* MosaicSafeGuestKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    if (key.length == 0) {
        key = [NSString stringWithFormat:@"pid-%d", getpid()];
    }
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safe appendFormat:@"%C", character];
        }
    }
    return safe;
}

static NSString* MosaicInputPath(void) {
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.shared"];
    if (groupURL == nil) {
        return nil;
    }
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/input" isDirectory:YES];
    return [[directoryURL URLByAppendingPathComponent:MosaicSafeGuestKey()]
        URLByAppendingPathExtension:@"jsonl"].path;
}

@implementation NSEvent
@synthesize type = _type;
@synthesize locationInWindow = _locationInWindow;
@synthesize modifierFlags = _modifierFlags;
@synthesize buttonNumber = _buttonNumber;
@synthesize timestamp = _timestamp;
@synthesize windowNumber = _windowNumber;
@synthesize subtype = _subtype;
@synthesize data1 = _data1;
@synthesize data2 = _data2;
@synthesize scrollingDeltaX = _scrollingDeltaX;
@synthesize scrollingDeltaY = _scrollingDeltaY;
@synthesize deltaX = _deltaX;
@synthesize deltaY = _deltaY;
@synthesize keyCode = _keyCode;
@synthesize characters = _characters;
@synthesize charactersIgnoringModifiers = _charactersIgnoringModifiers;
@synthesize isARepeat = _isARepeat;
@synthesize window = _window;

+ (instancetype)mosaicEventWithType:(NSEventType)type
                            location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                        buttonNumber:(NSInteger)buttonNumber
                     scrollingDeltaX:(double)scrollingDeltaX
                     scrollingDeltaY:(double)scrollingDeltaY
                            keyCode:(NSUInteger)keyCode
                         characters:(NSString*)characters
              charactersIgnoringModifiers:(NSString*)charactersIgnoringModifiers
                            isRepeat:(BOOL)isRepeat {
    NSEvent* event = [[self alloc] init];
    event.type = type;
    event.locationInWindow = location;
    event.modifierFlags = modifierFlags;
    event.buttonNumber = buttonNumber;
    event.timestamp = CFAbsoluteTimeGetCurrent();
    event.scrollingDeltaX = scrollingDeltaX;
    event.scrollingDeltaY = scrollingDeltaY;
    event.deltaX = scrollingDeltaX;
    event.deltaY = scrollingDeltaY;
    event.keyCode = keyCode;
    event.characters = characters ?: @"";
    event.charactersIgnoringModifiers = charactersIgnoringModifiers ?: event.characters;
    event.isARepeat = isRepeat;
    event.window = MosaicEventWindow;
    MosaicLastEventLocation = location;
    return event;
}

+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                            subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2 {
    NSEvent* event = [self mosaicEventWithType:type
                                      location:location
                                modifierFlags:modifierFlags
                                  buttonNumber:0
                               scrollingDeltaX:0.0
                               scrollingDeltaY:0.0
                                      keyCode:0
                                   characters:nil
                        charactersIgnoringModifiers:nil
                                      isRepeat:NO];
    event.timestamp = timestamp;
    event.windowNumber = windowNumber;
    event.subtype = subtype;
    event.data1 = data1;
    event.data2 = data2;
    (void)context;
    return event;
}

+ (CGPoint)mouseLocation { return MosaicLastEventLocation; }
+ (CGPoint)mouseLocationOutsideOfEventStream { return MosaicLastEventLocation; }
- (BOOL)hasPreciseScrollingDeltas { return YES; }
- (BOOL)isDirectionInvertedFromDevice { return NO; }
@end

/// Host-control messages share the same generation-keyed stream as pointer and
/// keyboard input. Keeping one transport prevents a second unauthenticated IPC
/// surface and makes the future runner-slot migration atomic.
static BOOL MosaicHandleControlPayload(NSDictionary* payload) {
    NSString* kind = payload[@"kind"];
    if ([kind isEqualToString:@"menuSnapshot"]) {
        MosaicPublishMainMenuSnapshot();
        return YES;
    }
    if ([kind isEqualToString:@"menuAction"]) {
        NSArray* path = payload[@"path"];
        if ([path isKindOfClass:NSArray.class]) MosaicPerformMainMenuActionPath(path);
        MosaicPublishMainMenuSnapshot();
        return YES;
    }
    return NO;
}

static void MosaicSendInputEventToView(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class] || MosaicHandleControlPayload(payload)) {
        return;
    }
    if (MosaicEventView == nil) return;

    NSString* kind = payload[@"kind"];
    id eventView = (id)MosaicEventView;
    CGRect viewBounds = ((CGRect (*)(id, SEL))objc_msgSend)(eventView, @selector(bounds));
    CGFloat width = MAX(1.0, viewBounds.size.width);
    CGFloat height = MAX(1.0, viewBounds.size.height);
    CGFloat x = MIN(MAX([payload[@"x"] doubleValue], 0.0), width);
    CGFloat y = MIN(MAX([payload[@"y"] doubleValue], 0.0), height);
    // UIKit and ImGui use a top-left origin, while an AppKit event location is
    // measured from the bottom-left of the content view.
    CGPoint location = CGPointMake(x, height - y);
    NSUInteger modifiers = (NSUInteger)[payload[@"modifiers"] unsignedIntegerValue];
    NSInteger button = [payload[@"button"] integerValue];
    NSUInteger keyCode = [payload[@"keyCode"] unsignedIntegerValue];
    NSEventType eventType = NSEventTypeApplicationDefined;
    if ([kind isEqualToString:@"mouseDown"]) {
        eventType = button == 1 ? NSEventTypeRightMouseDown :
                   button == 2 ? NSEventTypeOtherMouseDown : NSEventTypeLeftMouseDown;
    } else if ([kind isEqualToString:@"mouseUp"]) {
        eventType = button == 1 ? NSEventTypeRightMouseUp :
                   button == 2 ? NSEventTypeOtherMouseUp : NSEventTypeLeftMouseUp;
    } else if ([kind isEqualToString:@"mouseMove"]) {
        NSInteger buttons = [payload[@"buttons"] integerValue];
        if ((buttons & 2) != 0) eventType = NSEventTypeRightMouseDragged;
        else if ((buttons & 4) != 0) eventType = NSEventTypeOtherMouseDragged;
        else eventType = buttons != 0 ? NSEventTypeLeftMouseDragged : NSEventTypeMouseMoved;
    } else if ([kind isEqualToString:@"scroll"]) {
        eventType = NSEventTypeScrollWheel;
    } else if ([kind isEqualToString:@"keyDown"]) {
        eventType = NSEventTypeKeyDown;
    } else if ([kind isEqualToString:@"keyUp"]) {
        eventType = NSEventTypeKeyUp;
    } else if ([kind isEqualToString:@"flagsChanged"]) {
        eventType = NSEventTypeFlagsChanged;
    }
    NSEvent* event = [NSEvent mosaicEventWithType:eventType
                                          location:location
                                    modifierFlags:modifiers
                                      buttonNumber:button
                                   scrollingDeltaX:[payload[@"deltaX"] doubleValue]
                                   scrollingDeltaY:[payload[@"deltaY"] doubleValue]
                                          keyCode:keyCode
                                       characters:payload[@"characters"]
                            charactersIgnoringModifiers:payload[@"charactersIgnoringModifiers"]
                                          isRepeat:[payload[@"repeat"] boolValue]];
    SEL selector = NULL;
    if ([kind isEqualToString:@"mouseDown"]) {
        selector = button == 1 ? @selector(rightMouseDown:) :
                   button == 2 ? @selector(otherMouseDown:) : @selector(mouseDown:);
    } else if ([kind isEqualToString:@"mouseUp"]) {
        selector = button == 1 ? @selector(rightMouseUp:) :
                   button == 2 ? @selector(otherMouseUp:) : @selector(mouseUp:);
    } else if ([kind isEqualToString:@"mouseMove"]) {
        NSInteger buttons = [payload[@"buttons"] integerValue];
        if ((buttons & 2) != 0) selector = @selector(rightMouseDragged:);
        else if ((buttons & 4) != 0) selector = @selector(otherMouseDragged:);
        else selector = buttons != 0 ? @selector(mouseDragged:) : @selector(mouseMoved:);
    } else if ([kind isEqualToString:@"scroll"]) {
        selector = @selector(scrollWheel:);
    } else if ([kind isEqualToString:@"keyDown"]) {
        selector = @selector(keyDown:);
    } else if ([kind isEqualToString:@"keyUp"]) {
        selector = @selector(keyUp:);
    } else if ([kind isEqualToString:@"flagsChanged"]) {
        selector = @selector(flagsChanged:);
    }
    if (selector == NULL || ![eventView respondsToSelector:selector]) {
        return;
    }
    typedef void (*EventMessage)(id, SEL, id);
    ((EventMessage)objc_msgSend)(MosaicEventView, selector, event);
    if (!MosaicLoggedInput) {
        MosaicLoggedInput = YES;
        MosaicLogInputState("input event stream attached to GLFWContentView");
    }
}

void MosaicPollInputEvents(void) {
    NSString* path = MosaicInputPath();
    // Menu/control commands may arrive before the first AppKit content view has
    // materialized, so polling cannot depend on MosaicEventView being non-nil.
    if (path.length == 0) return;
    if (MosaicInputRemainder == nil) {
        MosaicInputRemainder = [NSMutableData data];
    }

    // The input file is an append-only stream. Reading it from byte zero on
    // every swap made the cost grow with the number of touch/mouse events and
    // eventually starved MemDBG's event loop. Tail only the newly appended
    // bytes, and retain one incomplete JSON line across polls.
    int fd = open(path.fileSystemRepresentation, O_RDONLY);
    if (fd < 0) return;
    struct stat attributes;
    if (fstat(fd, &attributes) != 0 || attributes.st_size < 0) {
        close(fd);
        return;
    }
    const uint64_t fileSize = (uint64_t)attributes.st_size;
    if ((uint64_t)MosaicInputOffset > fileSize) {
        MosaicInputOffset = 0;
        [MosaicInputRemainder setLength:0];
    }
    if ((uint64_t)MosaicInputOffset < fileSize &&
        lseek(fd, (off_t)MosaicInputOffset, SEEK_SET) != (off_t)-1) {
        uint8_t chunk[16 * 1024];
        size_t budget = 256 * 1024; // Bound input work per guest iteration.
        while (budget > 0) {
            const size_t requested = MIN(sizeof(chunk), budget);
            const ssize_t count = read(fd, chunk, requested);
            if (count <= 0) break;
            [MosaicInputRemainder appendBytes:chunk length:(NSUInteger)count];
            MosaicInputOffset += (NSUInteger)count;
            budget -= (size_t)count;
        }
    }
    close(fd);

    const uint8_t* bytes = MosaicInputRemainder.bytes;
    NSUInteger consumed = 0;
    for (NSUInteger index = 0; index < MosaicInputRemainder.length; ++index) {
        if (bytes[index] != '\n') continue;
        NSData* line = [MosaicInputRemainder subdataWithRange:
            NSMakeRange(consumed, index - consumed)];
        NSDictionary* payload = [NSJSONSerialization JSONObjectWithData:line options:0 error:nil];
        if ([payload isKindOfClass:NSDictionary.class]) {
            MosaicSendInputEventToView(payload);
        }
        consumed = index + 1;
    }
    if (consumed > 0) {
        [MosaicInputRemainder replaceBytesInRange:NSMakeRange(0, consumed)
                                        withBytes:NULL length:0];
    }
    // A malformed producer must not turn this stream into an unbounded
    // allocation. Drop an oversized partial line and recover on the next
    // complete event.
    if (MosaicInputRemainder.length > 1024 * 1024) {
        [MosaicInputRemainder setLength:0];
    }
}
