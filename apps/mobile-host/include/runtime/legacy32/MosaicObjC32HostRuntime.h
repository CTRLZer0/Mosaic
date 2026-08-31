/*
 * Mosaic — Apple Objective-C host adapter for Legacy32.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <memory>

#include <mosaic/legacy32/ObjC32HostRuntime.h>

std::unique_ptr<mosaic::legacy32::ObjC32HostRuntime>
MosaicCreateAppleObjC32HostRuntime();
