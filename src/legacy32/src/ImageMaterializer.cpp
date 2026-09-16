/*
 * Mosaic — ARM32 Mach-O guest image materialization.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <ImageMaterializer.h>

#include <Dyld32Rebaser.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    const uint64_t rounded = (static_cast<uint64_t>(value) + alignment - 1U) &
                             ~static_cast<uint64_t>(alignment - 1U);
    return rounded <= std::numeric_limits<uint32_t>::max()
        ? static_cast<uint32_t>(rounded)
        : 0U;
}

bool addSlide32(uint32_t value, int64_t slide, uint32_t& out) {
    if (slide >= 0) {
        const uint64_t positive = static_cast<uint64_t>(slide);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(slide + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

MemoryAccess accessFromVmProtection(int32_t protection) {
    uint8_t value = 0U;
    if ((protection & 0x1) != 0) value |= static_cast<uint8_t>(MemoryAccess::Read);
    if ((protection & 0x2) != 0) value |= static_cast<uint8_t>(MemoryAccess::Write);
    if ((protection & 0x4) != 0) value |= static_cast<uint8_t>(MemoryAccess::Execute);
    return static_cast<MemoryAccess>(value);
}

core::Status readFile(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("unable to determine ARM32 image size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() &&
        !stream.read(reinterpret_cast<char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()))) {
        return invalid("unable to read complete ARM32 image");
    }
    return core::Status::ok();
}

}  // namespace

core::Status ImageMaterializer::prepare(const std::string& sourcePath,
                                        const loader::ImageInfo& image,
                                        GuestAddressSpace& memory,
                                        int64_t slide,
                                        MaterializedImage& out) {
    out = {};
    if (!loader::is32BitArchitecture(image.architecture)) {
        return unsupported("image materializer requires an ARM32 Mach-O image");
    }

    std::vector<uint8_t> fileBytes;
    auto status = readFile(sourcePath, fileBytes);
    if (!status) return status;
    if (image.sliceOffset > fileBytes.size() ||
        image.sliceSize > fileBytes.size() - image.sliceOffset) {
        return invalid("ARM32 selected slice exceeds image bounds");
    }
    const auto slice = std::span<const uint8_t>(fileBytes).subspan(
        static_cast<size_t>(image.sliceOffset), static_cast<size_t>(image.sliceSize));

    MaterializedImage prepared;
    prepared.image = image;
    prepared.sourcePath = sourcePath;
    prepared.slide = slide;
    uint32_t preferredBase = std::numeric_limits<uint32_t>::max();

    for (const auto& segment : image.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0U) continue;
        if (segment.virtualAddress > std::numeric_limits<uint32_t>::max() ||
            segment.virtualSize > std::numeric_limits<uint32_t>::max() ||
            segment.fileOffset > std::numeric_limits<uint32_t>::max() ||
            segment.fileSize > std::numeric_limits<uint32_t>::max()) {
            rollback(memory, prepared);
            return invalid("ARM32 segment contains a value outside the 32-bit address model");
        }
        if (segment.fileSize > segment.virtualSize) {
            rollback(memory, prepared);
            return invalid("ARM32 segment file size exceeds virtual size");
        }

        const uint32_t preferredAddress = static_cast<uint32_t>(segment.virtualAddress);
        const uint32_t virtualSize = static_cast<uint32_t>(segment.virtualSize);
        if ((preferredAddress & (GuestAddressSpace::kPageSize - 1U)) != 0U) {
            rollback(memory, prepared);
            return invalid("ARM32 segment preferred address is not page aligned");
        }

        uint32_t runtimeAddress = 0U;
        if (!addSlide32(preferredAddress, slide, runtimeAddress) ||
            (runtimeAddress & (GuestAddressSpace::kPageSize - 1U)) != 0U) {
            rollback(memory, prepared);
            return invalid("ARM32 slid segment address is outside the page-aligned guest range");
        }

        const uint32_t mappedSize = alignUp(virtualSize, GuestAddressSpace::kPageSize);
        if (mappedSize == 0U ||
            static_cast<uint64_t>(runtimeAddress) + mappedSize > GuestAddressSpace::kAddressSpaceSize) {
            rollback(memory, prepared);
            return invalid("ARM32 segment mapping exceeds guest address space");
        }

        const MemoryAccess finalAccess = accessFromVmProtection(segment.initialProtection);
        if (hasAccess(finalAccess, MemoryAccess::Write) &&
            hasAccess(finalAccess, MemoryAccess::Execute)) {
            rollback(memory, prepared);
            return unsupported("Legacy32 refuses guest writable+executable Mach-O segments");
        }

        MemoryAccess preparationAccess = finalAccess | MemoryAccess::Write;
        if (!hasAccess(preparationAccess, MemoryAccess::Read)) {
            preparationAccess = preparationAccess | MemoryAccess::Read;
        }
        status = memory.map(runtimeAddress, mappedSize, preparationAccess);
        if (!status) {
            rollback(memory, prepared);
            return status;
        }
        prepared.finalProtections.push_back({runtimeAddress, mappedSize, finalAccess});
        preferredBase = std::min(preferredBase, preferredAddress);

        if (segment.fileSize != 0U) {
            if (segment.fileOffset > slice.size() ||
                segment.fileSize > slice.size() - segment.fileOffset) {
                rollback(memory, prepared);
                return invalid("ARM32 segment source range exceeds selected slice");
            }
            status = memory.write(
                runtimeAddress,
                slice.subspan(static_cast<size_t>(segment.fileOffset),
                              static_cast<size_t>(segment.fileSize)));
            if (!status) {
                rollback(memory, prepared);
                return status;
            }
        }

        const uint64_t entryFileOffset = image.entryPointOffset.has_value()
            ? (*image.entryPointOffset & (image.entryPointStackSize.has_value() ? ~uint64_t{1U} : ~uint64_t{0U}))
            : 0U;
        if (image.entryPointOffset.has_value() && !prepared.entryAddress.has_value() &&
            entryFileOffset >= segment.fileOffset &&
            entryFileOffset < segment.fileOffset + segment.fileSize) {
            const uint64_t delta = entryFileOffset - segment.fileOffset;
            if (delta > std::numeric_limits<uint32_t>::max() - runtimeAddress) {
                rollback(memory, prepared);
                return invalid("ARM32 slid entry point exceeds guest address range");
            }
            prepared.entryAddress = runtimeAddress + static_cast<uint32_t>(delta);
        }
    }

    if (preferredBase == std::numeric_limits<uint32_t>::max()) {
        rollback(memory, prepared);
        return invalid("ARM32 image has no materializable segment");
    }
    if (image.type == loader::ImageType::Executable &&
        image.entryPointOffset.has_value() && !prepared.entryAddress.has_value()) {
        rollback(memory, prepared);
        return invalid("ARM32 executable entry point is outside file-backed segments");
    }

    prepared.preferredBaseAddress = preferredBase;
    if (!addSlide32(preferredBase, slide, prepared.runtimeBaseAddress)) {
        rollback(memory, prepared);
        return invalid("ARM32 slid image base exceeds guest address range");
    }

    status = Dyld32Rebaser::apply(sourcePath, image, memory, slide, nullptr);
    if (!status) {
        rollback(memory, prepared);
        return status;
    }

    out = std::move(prepared);
    return core::Status::ok();
}

core::Status ImageMaterializer::finalizeProtections(
    GuestAddressSpace& memory,
    const MaterializedImage& image) {
    for (const auto& protection : image.finalProtections) {
        auto status = memory.protect(protection.address,
                                     protection.size,
                                     protection.access);
        if (!status) return status;
    }
    return core::Status::ok();
}

void ImageMaterializer::rollback(GuestAddressSpace& memory,
                                 const MaterializedImage& image) noexcept {
    for (auto it = image.finalProtections.rbegin();
         it != image.finalProtections.rend(); ++it) {
        (void)memory.unmap(it->address, it->size);
    }
}

}  // namespace mosaic::legacy32
