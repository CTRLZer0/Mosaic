/*
 * Mosaic — static AOT32 target discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. Static metadata is converted into the
 * immutable (guest PC, ARM/Thumb mode) block identity before execution.
 */
#pragma once

#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <AOT32GraphBuilder.h>
#include <GuestAddressSpace.h>
#include <ObjC32MetadataScanner.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

class AOT32SeedDiscovery {
public:
    // Adds LC_FUNCTION_STARTS entries for an image materialized at `slide`.
    static core::Status appendFunctionStarts(const loader::ImageInfo& image,
                                             int64_t slide,
                                             std::vector<AOT32BlockKey>& seeds);
    static core::Status appendFunctionStarts(const loader::ImageInfo& image,
                                             std::vector<AOT32BlockKey>& seeds) {
        return appendFunctionStarts(image, 0, seeds);
    }

    // Adds executable symbols decoded from the Mach-O export trie. Data,
    // absolute, thread-local and re-export entries are ignored deliberately;
    // exported code and resolver functions become immutable AOT candidates.
    static core::Status appendExports(const loader::ImageInfo& image,
                                      int64_t slide,
                                      std::vector<AOT32BlockKey>& seeds);
    static core::Status appendExports(const loader::ImageInfo& image,
                                      std::vector<AOT32BlockKey>& seeds) {
        return appendExports(image, 0, seeds);
    }

    // Adds every fixed-stride Mach-O S_SYMBOL_STUBS entry. The stub stride is
    // read from section.reserved2 in the original ARM32 slice, avoiding any
    // loader ABI expansion just for AOT metadata. Darwin ARMv7 symbol stubs are
    // ARM-state entry points even when reached from Thumb callers via BLX.
    static core::Status appendSymbolStubs(const std::string& sourcePath,
                                          const loader::ImageInfo& image,
                                          int64_t slide,
                                          std::vector<AOT32BlockKey>& seeds);
    static core::Status appendSymbolStubs(const std::string& sourcePath,
                                          const loader::ImageInfo& image,
                                          std::vector<AOT32BlockKey>& seeds) {
        return appendSymbolStubs(sourcePath, image, 0, seeds);
    }

    // Adds function pointers stored in __mod_init_func sections from materialized
    // guest memory. Section addresses are relocated by `slide`; function pointer
    // values are already rebased in guest memory and are not slid twice.
    static core::Status appendModuleInitializers(const GuestAddressSpace& memory,
                                                 const loader::ImageInfo& image,
                                                 int64_t slide,
                                                 std::vector<AOT32BlockKey>& seeds);
    static core::Status appendModuleInitializers(const GuestAddressSpace& memory,
                                                 const loader::ImageInfo& image,
                                                 std::vector<AOT32BlockKey>& seeds) {
        return appendModuleInitializers(memory, image, 0, seeds);
    }

    // Adds guest Objective-C IMPs discovered from the slid materialized image.
    // Pointer fields returned by the scanner are already runtime addresses.
    static core::Status appendObjectiveCIMPs(const GuestAddressSpace& memory,
                                             const loader::ImageInfo& image,
                                             int64_t slide,
                                             std::vector<AOT32BlockKey>& seeds,
                                             ObjC32MetadataReport* report = nullptr);
    static core::Status appendObjectiveCIMPs(const GuestAddressSpace& memory,
                                             const loader::ImageInfo& image,
                                             std::vector<AOT32BlockKey>& seeds,
                                             ObjC32MetadataReport* report = nullptr) {
        return appendObjectiveCIMPs(memory, image, 0, seeds, report);
    }
};

}  // namespace mosaic::legacy32
