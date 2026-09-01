/*
 * Mosaic — AppKit input compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: event objects and the append-only host input stream.
 * Changelog:
 * - 2026-09-01 — implement local NSEvent monitors over the existing Mosaic input path.
 * - 2026-08-29 — make input wakeup event-driven, keep a persistent descriptor, and bound flood work.
 * - 2026-08-29 — install generation-bound termination monitor outside the guest UI run loop.
 * - 2026-08-29 — reject non-finite pointer payloads and keep coordinates strictly inside logical bounds.
 * - 2026-08-28 — compile the private menu bridge in this transport unit and select runner app groups dynamically.
 * - 2026-08-28 — route host menu snapshots/actions over the existing bounded input stream.
 * - 2026-08-28 — extract input delivery from the AppKit core facade.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <dispatch/dispatch.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"
#import "MosaicHostedWebKit.inc"
#import "MosaicAppKitMenuBridge.inc"
#import "MosaicRunnerTerminationMonitor.m"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static NSUInteger MosaicInputOffset = 0;
static NSMutableData* MosaicInputRemainder;
static BOOL MosaicLoggedInput = NO;
static CGPoint MosaicLastEventLocation = {0.0, 0.0};

// The host writes an append-only stream. Keep one descriptor and let a vnode
// source tell the guest loop when work exists instead of open/fstat/close on
// every Qt/GLFW event-loop iteration.
static int MosaicInputFD = -1;
static dispatch_source_t MosaicInputSource;
static BOOL MosaicInputDirty = YES;
static BOOL MosaicInputNeedsReopen = NO;
static CFAbsoluteTime MosaicInputNextOpenAttempt = 0;
static NSString* MosaicOpenedInputPath;

static const NSUInteger MosaicInputMaxLineBytes = 16 * 1024;
static const NSUInteger MosaicInputMaxRemainderBytes = 128 * 1024;
static const NSUInteger MosaicInputMaxEventsPerPoll = 256;
static const size_t MosaicInputReadBudget = 64 * 1024;

@interface MosaicLocalEventMonitor : NSObject
@property(nonatomic) NSUInteger mask;
@property(nonatomic, copy) NSEvent* (^handler)(NSEvent* event);
@end

@implementation MosaicLocalEventMonitor
@end

static NSMutableArray<MosaicLocalEventMonitor*>* MosaicLocalEventMonitors;

static NSUInteger MosaicEventMaskForType(NSEventType type) {
    const NSInteger value = (NSInteger)type;
    if (value < 0 || value >= (NSInteger)(sizeof(NSUInteger) * 8)) return 0;
    return ((NSUInteger)1) << (NSUInteger)value;
}

static NSEvent* MosaicApplyLocalEventMonitors(NSEvent* event) {
    if (event == nil) return nil;
    NSArray<MosaicLocalEventMonitor*>* snapshot = nil;
    @synchronized([NSEvent class]) {
        snapshot = [MosaicLocalEventMonitors copy];
    }
    for (MosaicLocalEventMonitor* monitor in snapshot) {
        const NSUInteger eventMask = MosaicEventMaskForType(event.type);
        if (eventMask == 0 || (monitor.mask & eventMask) == 0) continue;
        event = monitor.handler != nil ? monitor.handler(event) : event;
        if (event == nil) return nil;
    }
    return event;
}

static SEL MosaicSelectorForEvent(NSEvent* event) {
    switch (event.type) {
        case NSEventTypeLeftMouseDown: return @selector(mouseDown:);
        case NSEventTypeRightMouseDown: return @selector(rightMouseDown:);
        case NSEventTypeOtherMouseDown: return @selector(otherMouseDown:);
        case NSEventTypeLeftMouseUp: return @selector(mouseUp:);
        case NSEventTypeRightMouseUp: return @selector(rightMouseUp:);
        case NSEventTypeOtherMouseUp: return @selector(otherMouseUp:);
        case NSEventTypeLeftMouseDragged: return @selector(mouseDragged:);
        case NSEventTypeRightMouseDragged: return @selector(rightMouseDragged:);
        case NSEventTypeOtherMouseDragged: return @selector(otherMouseDragged:);
        case NSEventTypeMouseMoved: return @selector(mouseMoved:);
        case NSEventTypeScrollWheel: return @selector(scrollWheel:);
        case NSEventTypeKeyDown: return @selector(keyDown:);
        case NSEventTypeKeyUp: return @selector(keyUp:);
        case NSEventTypeFlagsChanged: return @selector(flagsChanged:);
        default: return NULL;
    }
}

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
    NSURL* groupURL = MosaicRunnerContainerURL();
    if (groupURL == nil) return nil;
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/input" isDirectory:YES];
    return [[directoryURL URLByAppendingPathComponent:MosaicSafeGuestKey()]
        URLByAppendingPathExtension:@"jsonl"].path;
}

static void MosaicCloseInputStream(void) {
    if (MosaicInputSource != nil) {
        dispatch_source_cancel(MosaicInputSource);
        MosaicInputSource = nil;
    }
    if (MosaicInputFD >= 0) {
        close(MosaicInputFD);
        MosaicInputFD = -1;
    }
    MosaicOpenedInputPath = nil;
    MosaicInputNeedsReopen = NO;
}

static BOOL MosaicEnsureInputStream(NSString* path) {
    if (path.length == 0) return NO;

    if (MosaicInputNeedsReopen ||
        (MosaicOpenedInputPath != nil && ![MosaicOpenedInputPath isEqualToString:path])) {
        MosaicCloseInputStream();
        MosaicInputOffset = 0;
        [MosaicInputRemainder setLength:0];
    }
    if (MosaicInputFD >= 0) return YES;

    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (now < MosaicInputNextOpenAttempt) return NO;

    int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        // Input files are created lazily by the host. Avoid sixty failed open()
        // calls per second while a guest is idle or before its first event.
        MosaicInputNextOpenAttempt = now + 0.5;
        return NO;
    }

    MosaicInputFD = fd;
    MosaicOpenedInputPath = [path copy];
    MosaicInputDirty = YES;
    MosaicInputNextOpenAttempt = 0;

    dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE,
                                                       (uintptr_t)fd,
                                                       DISPATCH_VNODE_WRITE |
                                                       DISPATCH_VNODE_EXTEND |
                                                       DISPATCH_VNODE_DELETE |
                                                       DISPATCH_VNODE_RENAME |
                                                       DISPATCH_VNODE_REVOKE,
                                                       dispatch_get_main_queue());
    if (source != nil) {
        MosaicInputSource = source;
        dispatch_source_set_event_handler(source, ^{
            unsigned long flags = dispatch_source_get_data(source);
            MosaicInputDirty = YES;
            if ((flags & (DISPATCH_VNODE_DELETE |
                          DISPATCH_VNODE_RENAME |
                          DISPATCH_VNODE_REVOKE)) != 0) {
                MosaicInputNeedsReopen = YES;
            }
        });
        dispatch_resume(source);
    }
    return YES;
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

+ (id)addLocalMonitorForEventsMatchingMask:(NSUInteger)mask
                                   handler:(NSEvent* (^)(NSEvent* event))block {
    if (block == nil) return nil;
    MosaicLocalEventMonitor* monitor = [[MosaicLocalEventMonitor alloc] init];
    monitor.mask = mask;
    monitor.handler = block;
    @synchronized([NSEvent class]) {
        if (MosaicLocalEventMonitors == nil) {
            MosaicLocalEventMonitors = [NSMutableArray array];
        }
        [MosaicLocalEventMonitors addObject:monitor];
    }
    return monitor;
}

+ (void)removeMonitor:(id)eventMonitor {
    if (eventMonitor == nil) return;
    @synchronized([NSEvent class]) {
        NSUInteger index = [MosaicLocalEventMonitors indexOfObjectIdenticalTo:eventMonitor];
        if (index != NSNotFound) {
            [MosaicLocalEventMonitors removeObjectAtIndex:index];
        }
    }
}

+ (CGPoint)mouseLocation { return MosaicLastEventLocation; }
+ (CGPoint)mouseLocationOutsideOfEventStream { return MosaicLastEventLocation; }
- (BOOL)hasPreciseScrollingDeltas { return YES; }
- (BOOL)isDirectionInvertedFromDevice { return NO; }
@end

static BOOL MosaicHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedWebViewHandleControlPayload(payload)) return YES;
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

static CGFloat MosaicInputUpperBound(CGFloat extent) {
    if (!isfinite(extent) || extent <= 0.0) return 0.0;
    return nextafter(extent, 0.0);
}

static void MosaicSendInputEventToView(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class] || MosaicHandleControlPayload(payload)) return;
    if (MosaicEventView == nil) return;

    NSString* kind = payload[@"kind"];
    id eventView = (id)MosaicEventView;
    CGRect viewBounds = ((CGRect (*)(id, SEL))objc_msgSend)(eventView, @selector(bounds));
    CGFloat width = MAX(1.0, viewBounds.size.width);
    CGFloat height = MAX(1.0, viewBounds.size.height);
    const double rawX = [payload[@"x"] doubleValue];
    const double rawY = [payload[@"y"] doubleValue];
    if (!isfinite(rawX) || !isfinite(rawY)) return;
    CGFloat x = MIN(MAX((CGFloat)rawX, 0.0), MosaicInputUpperBound(width));
    CGFloat y = MIN(MAX((CGFloat)rawY, 0.0), MosaicInputUpperBound(height));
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
    event = MosaicApplyLocalEventMonitors(event);
    if (event == nil) return;

    SEL selector = MosaicSelectorForEvent(event);
    if (selector == NULL || ![eventView respondsToSelector:selector]) return;
    typedef void (*EventMessage)(id, SEL, id);
    ((EventMessage)objc_msgSend)(MosaicEventView, selector, event);
    if (!MosaicLoggedInput) {
        MosaicLoggedInput = YES;
        MosaicLogInputState("input event stream attached to guest view");
    }
}

void MosaicPollInputEvents(void) {
    NSString* path = MosaicInputPath();
    if (path.length == 0) return;
    if (MosaicInputRemainder == nil) MosaicInputRemainder = [NSMutableData data];
    if (!MosaicEnsureInputStream(path)) return;

    // With a vnode source installed, the overwhelmingly common idle path ends
    // here without touching the filesystem. If dispatch sources are unavailable,
    // keep compatibility by reading each poll from the persistent descriptor.
    if (MosaicInputSource != nil && !MosaicInputDirty) return;
    MosaicInputDirty = NO;

    struct stat attributes;
    if (fstat(MosaicInputFD, &attributes) != 0 || attributes.st_size < 0) {
        MosaicInputNeedsReopen = YES;
        return;
    }
    const uint64_t fileSize = (uint64_t)attributes.st_size;
    if ((uint64_t)MosaicInputOffset > fileSize) {
        MosaicInputOffset = 0;
        [MosaicInputRemainder setLength:0];
    }

    if ((uint64_t)MosaicInputOffset < fileSize &&
        lseek(MosaicInputFD, (off_t)MosaicInputOffset, SEEK_SET) != (off_t)-1) {
        uint8_t chunk[16 * 1024];
        size_t budget = MosaicInputReadBudget;
        while (budget > 0) {
            const size_t requested = MIN(sizeof(chunk), budget);
            const ssize_t count = read(MosaicInputFD, chunk, requested);
            if (count <= 0) break;
            [MosaicInputRemainder appendBytes:chunk length:(NSUInteger)count];
            MosaicInputOffset += (NSUInteger)count;
            budget -= (size_t)count;
        }
        if (budget == 0 && (uint64_t)MosaicInputOffset < fileSize) {
            MosaicInputDirty = YES; // yield, then continue a large backlog next tick
        }
    }

    const uint8_t* bytes = (const uint8_t*)MosaicInputRemainder.bytes;
    NSUInteger length = MosaicInputRemainder.length;
    NSUInteger lineStart = 0;
    NSUInteger consumed = 0;
    NSUInteger eventCount = 0;
    for (NSUInteger index = 0; index < length; ++index) {
        if (bytes[index] != '\n') continue;
        if (eventCount >= MosaicInputMaxEventsPerPoll) {
            MosaicInputDirty = YES;
            break;
        }

        NSRange range = NSMakeRange(lineStart, index - lineStart);
        if (range.length > 0 && range.length <= MosaicInputMaxLineBytes) {
            NSData* lineData = [MosaicInputRemainder subdataWithRange:range];
            NSDictionary* payload = [NSJSONSerialization JSONObjectWithData:lineData options:0 error:nil];
            if ([payload isKindOfClass:NSDictionary.class]) MosaicSendInputEventToView(payload);
        } else if (range.length > MosaicInputMaxLineBytes) {
            MosaicLogInputState("discarded oversized input event");
        }
        eventCount += 1;
        consumed = index + 1;
        lineStart = index + 1;
    }
    if (consumed > 0) {
        [MosaicInputRemainder replaceBytesInRange:NSMakeRange(0, consumed) withBytes:NULL length:0];
    }
    if (MosaicInputRemainder.length > MosaicInputMaxRemainderBytes) {
        [MosaicInputRemainder setLength:0];
        MosaicLogInputState("discarded oversized input backlog");
    }
}
