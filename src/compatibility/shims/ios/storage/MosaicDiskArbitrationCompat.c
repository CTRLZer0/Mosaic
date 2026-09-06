/*
 * Mosaic — canonical DiskArbitration compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: M4.framework/M4 DiskArbitration fallback surface.
 */

#include <stdint.h>
#include <stddef.h>

// iOS does not expose macOS DiskArbitration sessions to guest applications.
// Preserve the existing inert ABI surface while keeping its symbols scoped to
// the canonical M4 provider instead of the generic MC compatibility image.
#define MOSAIC_DA_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }
#define MOSAIC_DA_STUB_CONSTANT(name) \
    __attribute__((visibility("default"))) const void* name = NULL

MOSAIC_DA_STUB_FUNCTION(DADiskClaim)
MOSAIC_DA_STUB_FUNCTION(DADiskCopyDescription)
MOSAIC_DA_STUB_FUNCTION(DADiskCopyIOMedia)
MOSAIC_DA_STUB_FUNCTION(DADiskCopyWholeDisk)
MOSAIC_DA_STUB_FUNCTION(DADiskCreateFromBSDName)
MOSAIC_DA_STUB_FUNCTION(DADiskEject)
MOSAIC_DA_STUB_FUNCTION(DADiskUnclaim)
MOSAIC_DA_STUB_FUNCTION(DADiskUnmount)
MOSAIC_DA_STUB_FUNCTION(DADissenterCreate)
MOSAIC_DA_STUB_FUNCTION(DADissenterGetStatus)
MOSAIC_DA_STUB_FUNCTION(DADissenterGetStatusString)
MOSAIC_DA_STUB_FUNCTION(DARegisterDiskAppearedCallback)
MOSAIC_DA_STUB_FUNCTION(DARegisterDiskDescriptionChangedCallback)
MOSAIC_DA_STUB_FUNCTION(DARegisterDiskDisappearedCallback)
MOSAIC_DA_STUB_FUNCTION(DASessionCreate)
MOSAIC_DA_STUB_FUNCTION(DASessionScheduleWithRunLoop)
MOSAIC_DA_STUB_FUNCTION(DASessionUnscheduleFromRunLoop)

MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionDeviceModelKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionDeviceRevisionKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionDeviceVendorKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionMatchVolumeMountable);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionMediaBSDNameKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionMediaRemovableKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionMediaSizeKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionVolumeNameKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionVolumePathKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionVolumeUUIDKey);
MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionWatchVolumePath);

#undef MOSAIC_DA_STUB_FUNCTION
#undef MOSAIC_DA_STUB_CONSTANT
