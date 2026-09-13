/*
 * Mosaic — Apple Objective-C host adapter for Legacy32.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The mobile host deliberately reuses the core Legacy32 Apple adapter so the
 * desktop and iOS runners share one Objective-C ABI implementation.
 */
#import "MosaicObjC32HostRuntime.h"

#include <AppleObjC32HostRuntime.h>

std::unique_ptr<mosaic::legacy32::ObjC32HostRuntime>
MosaicCreateAppleObjC32HostRuntime() {
    return mosaic::legacy32::makeAppleObjC32HostRuntime();
}
