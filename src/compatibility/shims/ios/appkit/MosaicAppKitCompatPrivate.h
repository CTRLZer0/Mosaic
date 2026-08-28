/*
 * Mosaic — AppKit compatibility private contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: shared declarations for the AppKit compatibility surfaces.
 * Changelog:
 * - 2026-08-28 — introduce the private contract used by split AppKit surfaces.
 */

#ifndef MOSAIC_APPKIT_COMPAT_PRIVATE_H
#define MOSAIC_APPKIT_COMPAT_PRIVATE_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

typedef NSString* NSColorSpaceName;
typedef NSString* NSAppearanceName;
typedef NSString* NSPasteboardType;

@interface MOSAICAppKitStub : NSObject
@end

void MosaicTraceAppKit(const char* phase, Class objectClass, SEL selector);

extern NSString* const NSGenericRGBColorSpace;
extern NSString* const NSAppearanceNameAqua;

#endif

