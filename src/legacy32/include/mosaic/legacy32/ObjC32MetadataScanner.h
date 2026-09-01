/*
 * Mosaic — Objective-C 2 ARM32 metadata scanner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded discovery of guest Objective-C implementation pointers from
 * materialized 32-bit Mach-O metadata. It performs no host Objective-C calls.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct ObjC32MetadataReport {
    size_t classListEntries = 0;
    size_t categoryListEntries = 0;
    size_t classObjectsVisited = 0;
    size_t methodListsVisited = 0;
    size_t methodsVisited = 0;
};

class ObjC32MetadataScanner {
public:
    // Returns raw ARM32 IMP function pointers. The historical low Thumb bit is
    // intentionally preserved here and normalized by AOT32SeedDiscovery.
    static core::Status collectIMPs(const GuestAddressSpace& memory,
                                    const loader::ImageInfo& image,
                                    std::vector<uint32_t>& encodedIMPs,
                                    ObjC32MetadataReport* report = nullptr);
};

}  // namespace mosaic::legacy32
