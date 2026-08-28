/*
 * Mosaic — desktop guest presentation bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: decouples launch policy from the desktop window presenter.
 */
#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;
@class MosaicGuestConsoleController;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICDesktopGuestPresentationRequestedNotification;

@interface MOSAICDesktopGuestPresentationRequest : NSObject
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@property(nonatomic, strong) MosaicGuestConsoleController* guestController;
@property(nonatomic, assign, getter=isHandled) BOOL handled;
@end

NS_ASSUME_NONNULL_END
