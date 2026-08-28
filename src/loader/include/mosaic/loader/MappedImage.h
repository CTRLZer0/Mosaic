/*
 * Mosaic — materialized Mach-O image.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: normalized mapped-image storage and address translation.
 * Changelog:
 * - 2026-08-28: expose file-offset to mapped-offset translation for zero-I/O fixups.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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

    std::span<const uint8_t> bytes() const { return bytes_; }
    std::span<uint8_t> mutableBytesForRelocation() { return bytes_; }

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

    ImageInfo info_;
    uint64_t preferredBaseAddress_ = 0;
    uint64_t loadAddress_ = 0;
    std::optional<uint64_t> entryPointAddress_;
    std::vector<uint8_t> bytes_;
};

}  // namespace mosaic::loader
