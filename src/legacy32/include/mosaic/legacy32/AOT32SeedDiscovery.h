/*
 * Mosaic — static AOT32 target discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. Static metadata is converted into the
 * immutable (guest PC, ARM/Thumb mode) block identity before execution.
 */
#pragma once

#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/legacy32/ObjC32MetadataScanner.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

class AOT32SeedDiscovery {
public:
    // Adds all LC_FUNCTION_STARTS entries already decoded into ImageInfo.
    // The graph builder performs final deduplication with branch-discovered
    // blocks, so callers can safely combine multiple metadata sources.
    static core::Status appendFunctionStarts(const loader::ImageInfo& image,
                                             std::vector<AOT32BlockKey>& seeds);

    // Adds executable symbols decoded from the Mach-O export trie. Data,
    // absolute, thread-local and re-export entries are ignored deliberately;
    // exported code and resolver functions become immutable AOT candidates.
    static core::Status appendExports(const loader::ImageInfo& image,
                                      std::vector<AOT32BlockKey>& seeds);

    // Adds function pointers stored in __mod_init_func sections from the
    // materialized guest image. ARM's historical low bit is normalized into
    // explicit Thumb mode before the seed reaches graph discovery.
    //
    // This intentionally consumes guest memory rather than raw file bytes so
    // future dyld rebase/fixup application can happen before seed discovery
    // without changing this API.
    static core::Status appendModuleInitializers(const GuestAddressSpace& memory,
                                                 const loader::ImageInfo& image,
                                                 std::vector<AOT32BlockKey>& seeds);

    // Adds every guest Objective-C IMP discovered from ObjC2 class/metaclass and
    // category metadata. Relative method lists remain fail-closed until their
    // encoding has a dedicated bounded decoder.
    static core::Status appendObjectiveCIMPs(const GuestAddressSpace& memory,
                                             const loader::ImageInfo& image,
                                             std::vector<AOT32BlockKey>& seeds,
                                             ObjC32MetadataReport* report = nullptr);
};

}  // namespace mosaic::legacy32
