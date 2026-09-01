/*
 * Mosaic — experimental Android native image layout.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Converts validated Android ELF PT_LOAD metadata into a host-page-aware
 *         image layout without mapping or executing guest code.
 * Changelog:
 * - 2026-09-01: initial Apple 16 KiB aware native image layout contract.
 */
#pragma once

#include <cstdint>
#include <vector>

#include <mosaic/android/AndroidElf.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidNativeSegmentLayout {
    uint64_t fileOffset = 0;
    uint64_t fileSize = 0;
    uint64_t virtualAddress = 0;
    uint64_t memorySize = 0;

    /// Host-page-aligned guest virtual range occupied by this PT_LOAD segment.
    uint64_t pageStart = 0;
    uint64_t pageEnd = 0;

    bool readable = false;
    bool writable = false;
    bool executable = false;

    /// True when p_offset and p_vaddr have the same offset within a host page,
    /// allowing a file-backed mapping without re-packing the segment bytes.
    bool hostPageCongruent = false;
};

struct AndroidNativeImageLayout {
    uint64_t hostPageSize = 0;
    uint64_t imageStart = 0;
    uint64_t imageEnd = 0;
    uint64_t imageSize = 0;
    uint64_t maximumSegmentAlignment = 0;

    std::vector<AndroidNativeSegmentLayout> segments;

    /// At least one segment cannot be represented by direct file-backed host
    /// pages but can still be copied into anonymous storage.
    bool requiresCopyMapping = false;

    /// RX and RW guest ranges collapse into the same host page. Native direct
    /// execution cannot preserve Android's page permissions there without a
    /// translation/emulated-page path. This is expected for some legacy 4 KiB
    /// Android libraries on Apple's 16 KiB page-size devices.
    bool requiresPagePermissionEmulation = false;

    [[nodiscard]] bool directNativeMappingEligible() const noexcept {
        return !requiresCopyMapping && !requiresPagePermissionEmulation;
    }
};

/// Builds a mapping-independent layout from already validated PT_LOAD ranges.
/// The result deliberately classifies 4 KiB/16 KiB incompatibilities instead
/// of silently creating writable+executable host pages.
core::Status buildAndroidNativeImageLayout(const AndroidElfInfo& elf,
                                           uint64_t hostPageSize,
                                           AndroidNativeImageLayout& out);

}  // namespace mosaic::android
