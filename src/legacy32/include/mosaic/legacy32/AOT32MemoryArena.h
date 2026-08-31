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
    void release();

    const uint8_t* base() const { return base_; }
    uint8_t* base() { return base_; }
    bool reserved() const { return base_ != nullptr; }
    size_t hostPageSize() const { return hostPageSize_; }

private:
    uint8_t* base_ = nullptr;
    size_t hostPageSize_ = 0;
};

}  // namespace mosaic::legacy32
