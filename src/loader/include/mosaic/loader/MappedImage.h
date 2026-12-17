/*
 * Mosaic — materialized Mach-O image.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: normalized mapped-image storage and address translation.
 * Changelog:
 * - 2026-08-28: expose file-offset to mapped-offset translation for zero-I/O fixups.
 * - 2026-12-17: store materialized segments compactly so sparse shared-cache VM layouts
 *               can be mapped without zero-filled virtual-address pavers.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MappedImage {
public:
    const ImageInfo& info() const { return info_; }
    uint64_t preferredBaseAddress() const { return preferredBaseAddress_; }
    uint64_t loadAddress() const { return loadAddress_; }
    uint64_t slide() const { return loadAddress_ - preferredBaseAddress_; }
    std::optional<uint64_t> entryPointAddress() const { return entryPointAddress_; }

    // Compact materialized segment bytes. Address-translation helpers return
    // offsets into this span; virtual addresses may be non-contiguous.
    std::span<const uint8_t> bytes() const { return bytes_; }
    std::span<uint8_t> mutableBytesForRelocation() { return bytes_; }

    // Materialized segment layout in preferred virtual address order.
    struct MaterializedSegmentRange {
        uint64_t virtualAddress = 0;
        uint64_t virtualSize = 0;
        size_t storageOffset = 0;
    };
    std::vector<MaterializedSegmentRange> materializedSegmentRanges() const;

    // Add a synthetic read-only data segment inside an unused virtual gap (or
    // after the image when no gap fits), so loader-owned string/blob data gets
    // a real guest address without altering the Mach-O file layout.
    core::Status appendSyntheticSegment(std::string_view name,
                                        std::span<const uint8_t> bytes,
                                        uint64_t& virtualAddress);

    // Virtual-address extent from preferredBaseAddress() to the end of the
    // highest materialized segment. For dense images this equals bytes().size().
    uint64_t virtualSpanSize() const { return virtualSpanSize_; }
    // True when the compact storage matches the virtual layout (no VA gaps).
    bool isContiguous() const { return contiguous_; }

    std::optional<size_t> offsetForVMAddress(uint64_t preferredAddress,
                                             uint64_t size = 1) const;
    std::optional<size_t> offsetForRuntimeAddress(uint64_t runtimeAddress,
                                                  uint64_t size = 1) const;
    std::optional<size_t> offsetForFileOffset(uint64_t fileOffset,
                                              uint64_t size = 1) const;
    std::optional<uint64_t> runtimeAddressForVMAddress(uint64_t preferredAddress) const;
    std::optional<uint64_t> runtimeAddressForFileOffset(uint64_t fileOffset) const;

private:
    friend class MachOLoader;

    struct MaterializedSegment {
        uint64_t virtualAddress = 0;
        uint64_t virtualSize = 0;
        uint64_t fileOffset = 0;
        uint64_t fileSize = 0;
        size_t storageOffset = 0;
    };

    ImageInfo info_;
    uint64_t preferredBaseAddress_ = 0;
    uint64_t loadAddress_ = 0;
    uint64_t virtualSpanSize_ = 0;
    bool contiguous_ = true;
    std::optional<uint64_t> entryPointAddress_;
    std::vector<MaterializedSegment> materializedSegments_;
    std::vector<uint8_t> bytes_;
};

}  // namespace mosaic::loader
