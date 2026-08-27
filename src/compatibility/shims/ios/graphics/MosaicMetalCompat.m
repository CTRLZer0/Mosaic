/*
 * Mosaic — Metal compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: macOS Metal device enumeration compatibility on iOS.
 * Changelog:
 * - 2026-08-27 — replace the untyped observer fallback with native enumeration.
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

typedef void (^MosaicMetalDeviceNotificationHandler)(id<MTLDevice> device,
                                                     NSString* notificationName);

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
