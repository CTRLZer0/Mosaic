/*
 * Mosaic — Metal compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: macOS Metal device enumeration compatibility on iOS.
 * Changelog:
 * - 2026-08-27 — replace the untyped observer fallback with native enumeration.
 * - 2026-08-28 — move the provider into a standalone Metal framework.
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

typedef void (^MosaicMetalDeviceNotificationHandler)(id<MTLDevice> device,
                                                     NSString* notificationName);

// Keep the desktop enumeration entry point beside the provider that owns the
// Metal re-export. This avoids routing a Metal load through the broad SDK
// umbrella, whose optional framework dependencies are not required by Qt.
__attribute__((used, visibility("default")))
NSArray<id<MTLDevice>>* MTLCopyAllDevices(void) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[]);
    }
    return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[device]);
}

__attribute__((used, visibility("default")))
NSArray<id<MTLDevice>>* MTLCopyAllDevicesWithObserver(
    id<NSObject>* observer, MosaicMetalDeviceNotificationHandler handler) {
    if (observer != NULL) {
        *observer = nil;
    }
    NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
    if (handler != nil) {
        for (id<MTLDevice> device in devices) {
            handler(device, @"MTLDeviceWasAddedNotification");
        }
    }
    return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(devices);
}

__attribute__((used, visibility("default")))
void MTLRemoveDeviceObserver(id<NSObject> observer) {
    (void)observer;
}

__attribute__((used, visibility("default")))
NSString* const MTLDeviceRemovalRequestedNotification =
    @"MTLDeviceRemovalRequestedNotification";

__attribute__((used, visibility("default")))
NSString* const MTLDeviceWasRemovedNotification = @"MTLDeviceWasRemovedNotification";
