/*
 * Mosaic — direct guest-memory arena for AOT32.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. The arena reserves guest virtual-address space as
 * host data memory only. Guest execute permission never becomes host PROT_EXEC;
 * executable host code exists exclusively in the immutable AOT32 artifact.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena {
public:
    AOT32MemoryArena() = default;
    ~AOT32MemoryArena();

    AOT32MemoryArena(const AOT32MemoryArena&) = delete;
    AOT32MemoryArena& operator=(const AOT32MemoryArena&) = delete;

    core::Status reserve();
    core::Status populate(const GuestAddressSpace& source);

    /// Maps runtime-owned guest data into the reserved 32-bit arena. Dynamic
    /// mappings are host-page aligned and can never be executable.
    core::Status mapDataRegion(uint32_t address, uint32_t size, MemoryAccess access);
    core::Status unmapDataRegion(uint32_t address, uint32_t size);

    void release();

    // Runtime services must access the same backing bytes as translated AOT
    // blocks. These helpers preserve GuestAddressSpace-style bounds/access
    // validation while operating directly on the 4-GiB arena used by emitted
    // AArch64 loads/stores.
    core::Status read(uint32_t address, std::span<uint8_t> out) const;
    core::Status write(uint32_t address, std::span<const uint8_t> data);
    core::Status readCString(uint32_t address, size_t maximumBytes,
                             std::string& out) const;
    core::Status validate(uint32_t address, size_t size,
                          MemoryAccess access) const;

    const uint8_t* base() const { return base_; }
    uint8_t* base() { return base_; }
    bool reserved() const { return base_ != nullptr; }
    size_t hostPageSize() const { return hostPageSize_; }
    const std::vector<MemoryRegionInfo>& regions() const { return regions_; }

private:
    const MemoryRegionInfo* findRegion(uint32_t address, size_t size) const;

    uint8_t* base_ = nullptr;
    size_t hostPageSize_ = 0;
    std::vector<MemoryRegionInfo> regions_;
};

}  // namespace mosaic::legacy32
