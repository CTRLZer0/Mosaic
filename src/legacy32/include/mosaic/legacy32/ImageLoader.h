/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: materialize validated ARMv7 Mach-O images into guest memory.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/Arm32State.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct LoadedImage {
    loader::ImageInfo image;
    uint32_t entryAddress = 0;
    uint32_t preferredBaseAddress = 0;

    // Present for LC_UNIXTHREAD images. PC is canonical and CPSR carries the
    // actual ARM/Thumb state; AOT preparation must not guess this from offsets.
    std::optional<Arm32State> initialThreadState;
};

struct InitialStack {
    uint32_t guardLow = 0;
    uint32_t base = 0;
    uint32_t size = 0;
    uint32_t guardHigh = 0;
    uint32_t stackPointer = 0;
};

class ImageLoader {
public:
    explicit ImageLoader(GuestAddressSpace& memory) : memory_(memory) {}

    core::Status loadExecutable(const std::string& path, LoadedImage& out);
    core::Status reserveStack(uint32_t requestedSize, InitialStack& out,
                              uint32_t preferredTop = 0x2f000000U);

private:
    core::Status materialize(const std::string& path,
                             const loader::ImageInfo& image,
                             LoadedImage& out);

    GuestAddressSpace& memory_;
};

}  // namespace mosaic::legacy32
