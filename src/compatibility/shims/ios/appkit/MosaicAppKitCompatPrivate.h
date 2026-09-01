/*
 * Mosaic — AppKit compatibility private contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: shared declarations for the AppKit compatibility surfaces.
 * Changelog:
 * - 2026-09-01 — declare the typed local NSEvent monitor contract shared by input paths.
 * - 2026-08-30 — expose trust-gated semantic host binding and state-pair registration.
 * - 2026-08-29 — merge Qt/IOSurface capture contracts with slot-aware transport helpers.
 * - 2026-08-28 — centralize runner app-group selection for slot-aware transport migration.
 * - 2026-08-28 — add host-facing main-menu snapshot/action bridge.
 * - 2026-08-28 — introduce the private contract used by split AppKit surfaces.
 * - 2026-08-28 — centralize event types and cross-surface input state.
 */

#ifndef MOSAIC_APPKIT_COMPAT_PRIVATE_H
#define MOSAIC_APPKIT_COMPAT_PRIVATE_H

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#include <objc/runtime.h>

typedef NSString* NSColorSpaceName;
typedef NSString* NSAppearanceName;
typedef NSString* NSPasteboardType;

@interface MOSAICAppKitStub : NSObject
@end

typedef NSUInteger NSEventType;
typedef NSUInteger NSEventGestureAxis;
typedef NSUInteger NSEventMask;
enum {
    NSEventTypeLeftMouseDown = 1,
    NSEventTypeLeftMouseUp = 2,
    NSEventTypeRightMouseDown = 3,
    NSEventTypeRightMouseUp = 4,
    NSEventTypeMouseMoved = 5,
    NSEventTypeLeftMouseDragged = 6,
    NSEventTypeRightMouseDragged = 7,
    NSEventTypeMouseEntered = 8,
    NSEventTypeMouseExited = 9,
    NSEventTypeKeyDown = 10,
    NSEventTypeKeyUp = 11,
    NSEventTypeFlagsChanged = 12,
    NSEventTypeScrollWheel = 22,
    NSEventTypeApplicationDefined = 15,
    NSEventTypeOtherMouseDown = 25,
    NSEventTypeOtherMouseUp = 26,
    NSEventTypeOtherMouseDragged = 27,
};

@class NSWindow;
@class NSEvent;
@class NSView;
@class CALayer;

@interface NSEvent : MOSAICAppKitStub
@property(nonatomic, assign) NSEventType type;
@property(nonatomic, assign) CGPoint locationInWindow;
@property(nonatomic, assign) NSUInteger modifierFlags;
@property(nonatomic, assign) NSInteger buttonNumber;
@property(nonatomic, assign) NSTimeInterval timestamp;
@property(nonatomic, assign) NSInteger windowNumber;
@property(nonatomic, assign) short subtype;
@property(nonatomic, assign) NSInteger data1;
@property(nonatomic, assign) NSInteger data2;
@property(nonatomic, assign) double scrollingDeltaX;
@property(nonatomic, assign) double scrollingDeltaY;
@property(nonatomic, assign) double deltaX;
@property(nonatomic, assign) double deltaY;
@property(nonatomic, assign) NSUInteger keyCode;
@property(nonatomic, copy) NSString* characters;
@property(nonatomic, copy) NSString* charactersIgnoringModifiers;
@property(nonatomic, assign) BOOL isARepeat;
@property(nonatomic, strong) NSWindow* window;
+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                            subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2;
+ (instancetype)mosaicEventWithType:(NSEventType)type
                            location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                        buttonNumber:(NSInteger)buttonNumber
                     scrollingDeltaX:(double)scrollingDeltaX
                     scrollingDeltaY:(double)scrollingDeltaY
                            keyCode:(NSUInteger)keyCode
                         characters:(NSString*)characters
              charactersIgnoringModifiers:(NSString*)charactersIgnoringModifiers
                            isRepeat:(BOOL)isRepeat;
+ (id)addLocalMonitorForEventsMatchingMask:(NSEventMask)mask
                                   handler:(NSEvent* (^)(NSEvent* event))block;
+ (void)removeMonitor:(id)eventMonitor;
+ (CGPoint)mouseLocation;
+ (CGPoint)mouseLocationOutsideOfEventStream;
- (BOOL)hasPreciseScrollingDeltas;
- (BOOL)isDirectionInvertedFromDevice;
@end

extern NSView* MosaicEventView;
extern NSWindow* MosaicEventWindow;
void MosaicPollInputEvents(void);

/// Runtime-selected application-group identifier for the current runner slot.
/// Returns nil when the process is not running from a packaged slot identity.
NSString* _Nullable MosaicRunnerApplicationGroupIdentifier(void);
NSURL* _Nullable MosaicRunnerContainerURL(void);

/// Emits the current NSApplication main menu as a bounded JSON snapshot on the
/// runner output stream. The host uses this to render native desktop menu chrome.
void MosaicPublishMainMenuSnapshot(void);
/// Executes one menu item selected by the host. `path` is an array of item
/// indices from the root NSMenu to the target NSMenuItem.
void MosaicPerformMainMenuActionPath(NSArray<NSNumber*>* path);

// The AppKit view surface owns guest-created layers. The layer surface uses
// this contract to capture raster and IOSurface backing-store contents without
// depending on a particular Qt or Cocoa implementation detail.
void MosaicTrackGuestLayer(CALayer* layer);
BOOL MosaicIsGuestLayer(CALayer* layer);
void MosaicRegisterCreatedIOSurface(IOSurfaceRef surface);
void MosaicEnsureMetalCapture(void);
void MosaicCaptureQtBackingStoreFromAppKitCallback(CALayer* layer,
                                                   void* callerFrame,
                                                   void* returnAddress);

void MosaicTraceAppKit(const char* phase, Class objectClass, SEL selector);

/// Associates a compatibility facade with a real host object. Semantic native
/// forwarding uses this relationship only when a verified contract explicitly
/// permits the forwarding; it never guesses a target from class names alone.
void MosaicSemanticBindHostObject(id target, id _Nullable hostObject);

/// Registers a built-in state invariant for a property-like selector pair.
/// The getter is not given a synthetic default: it becomes valid only after the
/// setter has established state, preventing silent zero/nil fabrication.
void MosaicSemanticRegisterBuiltInStatePair(Class targetClass,
                                            SEL getter,
                                            const char* getterABI,
                                            SEL setter,
                                            const char* setterABI,
                                            NSUInteger stateSlot);

extern NSString* const NSGenericRGBColorSpace;
extern NSString* const NSGenericCMYKColorSpace;
extern NSString* const NSAppearanceNameAqua;

#endif
