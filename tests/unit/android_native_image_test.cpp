/*
 * Mosaic — Android native image layout contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Exercises direct, copy and emulated-page native mapping decisions.
 * Changelog:
 * - 2026-09-01: initial 4 KiB/16 KiB host-page layout coverage.
 */
#include <mosaic/android/AndroidNativeImage.h>

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
    using namespace mosaic::android;

    AndroidElfInfo ordinary;
    ordinary.loadSegments = {
        AndroidElfLoadSegment{0x0000, 0x2000, 0x10000, 0x2000, 0x1000, 0x5},
        AndroidElfLoadSegment{0x2000, 0x1000, 0x12000, 0x2000, 0x1000, 0x6},
    };

    AndroidNativeImageLayout fourKiB;
    assert(buildAndroidNativeImageLayout(ordinary, 4096, fourKiB));
    assert(fourKiB.hostPageSize == 4096);
    assert(fourKiB.imageStart == 0x10000);
    assert(fourKiB.imageEnd == 0x14000);
    assert(fourKiB.imageSize == 0x4000);
    assert(!fourKiB.requiresCopyMapping);
    assert(!fourKiB.requiresPagePermissionEmulation);
    assert(fourKiB.directNativeMappingEligible());

    AndroidNativeImageLayout sixteenKiB;
    assert(buildAndroidNativeImageLayout(ordinary, 16 * 1024, sixteenKiB));
    assert(!sixteenKiB.requiresCopyMapping);
    assert(sixteenKiB.requiresPagePermissionEmulation);
    assert(!sixteenKiB.directNativeMappingEligible());

    // A perfectly valid 4 KiB ELF congruence can cease to be congruent at the
    // 16 KiB host-page granularity. Such an image needs anonymous copy mapping,
    // but not DBT if final host-page permissions do not conflict.
    AndroidElfInfo copyOnly;
    copyOnly.loadSegments = {
        AndroidElfLoadSegment{0x0000, 0x1000, 0x11000, 0x1000, 0x1000, 0x5},
    };
    AndroidNativeImageLayout copied;
    assert(buildAndroidNativeImageLayout(copyOnly, 16 * 1024, copied));
    assert(copied.requiresCopyMapping);
    assert(!copied.requiresPagePermissionEmulation);
    assert(!copied.directNativeMappingEligible());
    assert(copied.segments.size() == 1);
    assert(!copied.segments[0].hostPageCongruent);

    AndroidElfInfo writableExecutable;
    writableExecutable.loadSegments = {
        AndroidElfLoadSegment{0, 0x1000, 0x10000, 0x1000, 0x1000, 0x7},
    };
    AndroidNativeImageLayout rejected;
    const auto wxStatus = buildAndroidNativeImageLayout(
        writableExecutable, 16 * 1024, rejected);
    assert(!wxStatus);
    assert(wxStatus.code == mosaic::core::StatusCode::Unsupported);

    const auto badPageStatus = buildAndroidNativeImageLayout(ordinary, 6000, rejected);
    assert(!badPageStatus);
    assert(badPageStatus.code == mosaic::core::StatusCode::InvalidArgument);

    AndroidElfInfo overflow;
    overflow.loadSegments = {
        AndroidElfLoadSegment{0, 1,
                              std::numeric_limits<uint64_t>::max() - 0x1000,
                              0x2000, 0x1000, 0x4},
    };
    const auto overflowStatus = buildAndroidNativeImageLayout(
        overflow, 16 * 1024, rejected);
    assert(!overflowStatus);
    assert(overflowStatus.code == mosaic::core::StatusCode::InvalidFormat);

    return 0;
}
