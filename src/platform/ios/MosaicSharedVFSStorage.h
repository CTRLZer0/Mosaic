/*
 * Mosaic — shared VFS storage contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: app-group backed Mosaic VFS roots shared with the File Provider appex.
 * Changelog:
 * - 2026-08-29: initial shared-storage and legacy migration contract.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICVFSAppGroupIdentifier;
FOUNDATION_EXPORT NSString* const MOSAICVFSRootDirectoryName;

FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSContainerURL(void);
FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSRootURL(void);
FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSApplicationsURL(void);
FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSFilesURL(void);
FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSAppDataURL(void);
FOUNDATION_EXPORT NSURL* _Nullable MOSAICSharedVFSSharedURL(void);

/// Creates the four curated mounts in the dedicated VFS app group.
FOUNDATION_EXPORT BOOL MOSAICEnsureSharedVFSLayout(NSError* _Nullable * _Nullable error);

/// Copies pre-app-group data into the shared VFS exactly once. Source data is
/// intentionally left intact after a successful migration; destructive cleanup
/// belongs to an explicit storage-maintenance flow, never app bootstrap.
FOUNDATION_EXPORT BOOL MOSAICMigrateLegacyVFSIfNeeded(NSURL* legacyDocumentsURL,
                                                       NSError* _Nullable * _Nullable error);

NS_ASSUME_NONNULL_END
