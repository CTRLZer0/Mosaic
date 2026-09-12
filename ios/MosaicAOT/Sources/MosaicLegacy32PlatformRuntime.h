/*
 * Mosaic — Legacy32 runner platform-import runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <memory>

#include <mosaic/legacy32/AOT32ExternalRuntime.h>
#include <mosaic/legacy32/AOT32MemoryArena.h>
#include <mosaic/legacy32/Dyld32PlatformImports.h>

std::unique_ptr<mosaic::legacy32::AOT32ExternalRuntime>
MosaicCreateLegacy32PlatformRuntime(
    const mosaic::legacy32::Dyld32PlatformImportRegistry& imports,
    mosaic::legacy32::AOT32MemoryArena& memory);
