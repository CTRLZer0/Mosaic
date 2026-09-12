/*
 * Mosaic — ARM32 Mach-O guest image materialization.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. Images are mapped as guest data;
 * ARM32 executable permissions describe guest semantics only and never make the
 * original machine code executable by the host CPU.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct MaterializedImageProtection {
    uint32_t address = 0;
    uint32_t size = 0;
    MemoryAccess access = MemoryAccess::Read;
};

struct MaterializedImage {
    loader::ImageInfo image;
    std::string sourcePath;
    int64_t slide = 0;
    uint32_t preferredBaseAddress = 0;
    uint32_t runtimeBaseAddress = 0;
    std::optional<uint32_t> entryAddress;
    std::vector<MaterializedImageProtection> finalProtections;
};

class ImageMaterializer {
public:
    // Maps/copies one validated ARM32 image at `slide` and applies classic
    // rebasing while every segment is still writable. Final VM protections are
    // deliberately deferred so the image-set loader can bind all images first.
    static core::Status prepare(const std::string& sourcePath,
                                const loader::ImageInfo& image,
                                GuestAddressSpace& memory,
                                int64_t slide,
                                MaterializedImage& out);

    // Installs the Mach-O segment protections after all preparation-time fixups
    // and binds have completed. Guest W+X segments are rejected by prepare().
    static core::Status finalizeProtections(GuestAddressSpace& memory,
                                            const MaterializedImage& image);

    // Best-effort teardown for a partially prepared generation. Safe to call on
    // an empty/default MaterializedImage.
    static void rollback(GuestAddressSpace& memory,
                         const MaterializedImage& image) noexcept;
};

}  // namespace mosaic::legacy32
