/*
 * Mosaic — experimental Android native relocation application.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Applies the supported AArch64 dynamic relocation tier to an already
 *         mapped Android image using the dependency-scoped native namespace.
 * Changelog:
 * - 2026-09-01: initial relocation application contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <mosaic/android/AndroidNativeSymbols.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidNativeWritableImageView {
    size_t planLibraryIndex = 0;

    /// Contiguous host storage representing [imageVirtualStart,
    /// imageVirtualStart + memory.size()) from the guest ELF image.
    std::span<uint8_t> memory;
    uint64_t imageVirtualStart = 0;

    /// Native load bias used for RELATIVE relocations and local symbol values.
    uint64_t loadBias = 0;
};

struct AndroidNativeRelocationReport {
    size_t applied = 0;
    size_t skippedNone = 0;
    size_t weakUnresolved = 0;
};

/// Applies the first native AArch64 relocation tier (RELATIVE, ABS64, GLOB_DAT,
/// JUMP_SLOT). TLS, COPY and IFUNC classes remain rejected by the decoder.
/// Undefined weak references resolve to zero as required by ELF semantics.
core::Status applyAndroidNativeRelocations(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> symbolImages,
    const AndroidNativeWritableImageView& target,
    const AndroidNativeRelocationSet& relocations,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeRelocationReport& out);

}  // namespace mosaic::android
