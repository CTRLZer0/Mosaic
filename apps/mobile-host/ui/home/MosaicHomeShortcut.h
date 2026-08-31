/*
 * Mosaic — iPad Home Screen shortcut export.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: user-initiated Web Clip profiles that deep-link into Mosaic apps.
 * Changelog:
 * - 2026-08-28: initial custom name/icon Home Screen shortcut exporter.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICHomeShortcutExporter : NSObject

/// Writes an unsigned, user-installable .mobileconfig containing one removable
/// Web Clip. The profile carries no MDM payload and performs no silent install;
/// iPadOS remains responsible for explicit user approval.
+ (nullable NSURL*)exportProfileForEntry:(MOSAICLibraryEntry*)entry
                                    name:(NSString*)name
                                    icon:(nullable UIImage*)icon
                                   error:(NSError** _Nullable)error;

@end

NS_ASSUME_NONNULL_END
