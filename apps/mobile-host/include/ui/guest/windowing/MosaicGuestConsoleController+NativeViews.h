/*
 * Mosaic — native guest child-view presentation contract
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: attaches native UIKit-backed guest child views to top-level windows
 * already owned by Mosaic WindowServer. WebKit is one producer; SwiftUI and
 * other native host adapters may reuse the same contract.
 * Changelog:
 * - 2026-09-01: initial generic WindowServer-owned native child-view bridge.
 */
#pragma once

#import "MosaicGuestConsoleController.h"
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (MosaicNativeGuestViews)
- (void)mosaic_registerNativeGuestView:(UIView*)view identifier:(NSString*)identifier;
- (void)mosaic_setNativeGuestViewOwnerWindowID:(uint64_t)ownerWindowID
                                     identifier:(NSString*)identifier;
- (void)mosaic_setNativeGuestViewLogicalFrame:(CGRect)logicalFrame
                                    identifier:(NSString*)identifier;
- (void)mosaic_setNativeGuestViewFillsOwner:(BOOL)fillsOwner
                                  identifier:(NSString*)identifier;
- (void)mosaic_setNativeGuestViewVisible:(BOOL)visible
                               identifier:(NSString*)identifier;
- (void)mosaic_unregisterNativeGuestViewWithIdentifier:(NSString*)identifier;
- (void)mosaic_layoutNativeGuestViews;
@end

NS_ASSUME_NONNULL_END
