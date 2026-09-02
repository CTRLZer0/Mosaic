/*
 * Mosaic — macOS flat package importer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: non-executing PKG payload extraction for application import.
 * Changelog:
 * - 2026-09-02 — initial implementation.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^MOSAICPackageProgressHandler)(double fraction);

@interface MOSAICPackage : NSObject

/// Extracts application bundles carried by a flat XAR .pkg. Installer scripts,
/// Distribution logic and pre/postinstall hooks are never executed.
+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)packageURL
                                                toDirectory:(NSURL*)destinationDirectory
                                                   progress:(nullable MOSAICPackageProgressHandler)progress
                                                      error:(NSError**)error;

@end

NS_ASSUME_NONNULL_END
