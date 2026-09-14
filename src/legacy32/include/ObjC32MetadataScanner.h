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
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct ObjC32MetadataReport {
    size_t classListEntries = 0;
    size_t categoryListEntries = 0;
    size_t classObjectsVisited = 0;
    size_t methodListsVisited = 0;
    size_t methodsVisited = 0;
};

struct ObjC32MethodMetadata {
    std::string className;
    std::string selector;
    std::string typeEncoding;
    bool classMethod = false;
    uint32_t classAddress = 0;
    uint32_t selectorAddress = 0;
    uint32_t imp = 0;
};

class ObjC32MetadataScanner {
public:
    // Returns raw ARM32 IMP function pointers from the materialized image. The
    // historical low Thumb bit is intentionally preserved and normalized later
    // by AOT32SeedDiscovery. `slide` relocates section VM addresses; pointer
    // fields read from guest memory are already rebased and must not be slid a
    // second time.
    static core::Status collectIMPs(const GuestAddressSpace& memory,
                                    const loader::ImageInfo& image,
                                    int64_t slide,
                                    std::vector<uint32_t>& encodedIMPs,
                                    ObjC32MetadataReport* report = nullptr);

    // Preferred-address compatibility overload used by single-image callers.
    static core::Status collectIMPs(const GuestAddressSpace& memory,
                                    const loader::ImageInfo& image,
                                    std::vector<uint32_t>& encodedIMPs,
                                    ObjC32MetadataReport* report = nullptr) {
        return collectIMPs(memory, image, 0, encodedIMPs, report);
    }

    // Collects absolute Objective-C method descriptors after dyld rebasing/binding.
    // The selector/type strings are read from guest metadata and can therefore
    // drive an ARM32 ABI bridge without a generated global signature catalog.
    using ImportedClassNameResolver =
        std::function<std::optional<std::string>(uint32_t guestClassToken)>;

    static core::Status collectMethods(const GuestAddressSpace& memory,
                                       const loader::ImageInfo& image,
                                       int64_t slide,
                                       std::vector<ObjC32MethodMetadata>& methods,
                                       ObjC32MetadataReport* report = nullptr,
                                       ImportedClassNameResolver importedClassName = {});
};

}  // namespace mosaic::legacy32
