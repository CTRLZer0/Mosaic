/*
 * Mosaic — iPhone guest lifecycle helper.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: removes a terminal guest surface without racing another controller.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicPhoneController+GuestLifecycle.h"

#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPhoneController (GuestLifecyclePrivateAccess)
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* surfaceControllers;
@property(nonatomic, copy) NSString* activeSurfaceIdentifier;
@property(nonatomic, strong, nullable) MosaicGuestConsoleController* activeGuestController;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* activeGuestEntry;
- (void)showHomeAnimated:(BOOL)animated;
@end

@implementation MosaicPhoneController (GuestLifecycle)

- (void)mosaicHandleTerminalGuestController:(MosaicGuestConsoleController*)controller {
    if (controller == nil || self.activeGuestController != controller) return;
    NSString* entryID = self.activeGuestEntry.entryID;
    NSString* surfaceID = entryID.length > 0 ? [@"guest." stringByAppendingString:entryID] : nil;

    [controller willMoveToParentViewController:nil];
    [controller.view removeFromSuperview];
    [controller removeFromParentViewController];
    if (surfaceID.length > 0 && self.surfaceControllers[surfaceID] == controller) {
        [self.surfaceControllers removeObjectForKey:surfaceID];
    }
    self.activeGuestController = nil;
    self.activeGuestEntry = nil;
    if (surfaceID.length > 0 && [self.activeSurfaceIdentifier isEqualToString:surfaceID]) {
        [self showHomeAnimated:YES];
    }
}

@end

NS_ASSUME_NONNULL_END
