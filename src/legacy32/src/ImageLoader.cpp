/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/ImageLoader.h>

#include <mosaic/loader/MachO32FunctionStarts.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32ThreadState.h>

#include <algorithm>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    const uint64_t rounded = (static_cast<uint64_t>(value) + alignment - 1U) &
                             ~static_cast<uint64_t>(alignment - 1U);
    return rounded <= std::numeric_limits<uint32_t>::max()
        ? static_cast<uint32_t>(rounded) : 0;
}

MemoryAccess accessFromVmProtection(int32_t protection) {
    uint8_t value = 0;
    if ((protection & 0x1) != 0) value |= static_cast<uint8_t>(MemoryAccess::Read);
    if ((protection & 0x2) != 0) value |= static_cast<uint8_t>(MemoryAccess::Write);
    if ((protection & 0x4) != 0) value |= static_cast<uint8_t>(MemoryAccess::Execute);
    return static_cast<MemoryAccess>(value);
}

core::Status readFile(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 executable: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("unable to determine ARM32 executable size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return invalid("unable to read complete ARM32 executable");
    }
    return core::Status::ok();
}

bool overlaps(uint32_t address, uint32_t size, const MemoryRegionInfo& region) {
    const uint64_t end = static_cast<uint64_t>(address) + size;
    const uint64_t regionEnd = static_cast<uint64_t>(region.address) + region.size;
    return address < regionEnd && region.address < end;
}

Arm32State convertThreadState(const loader::Arm32InitialThreadState& source) {
    Arm32State state;
    state.r = source.registers;
    state.sp = source.sp;
    state.lr = source.lr;
    state.pc = source.pc;
    state.cpsr = source.cpsr;
    return state;
}

}  // namespace

core::Status ImageLoader::loadExecutable(const std::string& path, LoadedImage& out) {
    out = {};

    loader::ImageInfo image;
    auto status = loader::MachO32Inspector().inspectImage(path, image);
    if (!status) return status;
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "legacy runtime received a non-ARM32 image");
    }
    if (image.type != loader::ImageType::Executable) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "legacy runtime entry image must be MH_EXECUTE");
    }
    if (!image.entryPointOffset.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "ARM32 executable has no LC_MAIN/LC_UNIXTHREAD entry point");
    }

    // Resolve static indirect-call targets while the original Mach-O is still
    // available. These entries become immutable AOT graph seeds later; runtime
    // BX/BLX dispatch is never allowed to translate a missing target on demand.
    status = loader::MachO32FunctionStarts::decode(path, image);
    if (!status) return status;

    // Preserve the complete historical entry state. Live iOS ARM32 binaries can
    // begin in Thumb mode; treating LC_UNIXTHREAD as only a file-offset source
    // would silently discard CPSR.T and start the AOT frontend in the wrong ISA.
    std::optional<loader::Arm32InitialThreadState> threadState;
    status = loader::MachO32ThreadState::decode(path, image, threadState);
    if (!status) return status;

    status = materialize(path, image, out);
    if (!status) return status;

    if (threadState.has_value()) {
        out.initialThreadState = convertThreadState(*threadState);
        out.entryAddress = threadState->pc;
    } else {
        // LC_MAIN does not carry ARM/Thumb mode. Function-start metadata is an
        // acceptable static authority when it names the exact entry address.
        const auto match = std::find_if(image.functionStarts.begin(), image.functionStarts.end(),
            [&](const loader::FunctionStartInfo& function) {
                return function.address == out.entryAddress;
            });
        if (match != image.functionStarts.end()) {
            Arm32State initial;
            initial.pc = out.entryAddress;
            initial.setThumb(match->thumb);
            out.initialThreadState = initial;
        }
    }
    return core::Status::ok();
}

core::Status ImageLoader::materialize(const std::string& path,
                                      const loader::ImageInfo& image,
                                      LoadedImage& out) {
    std::vector<uint8_t> fileBytes;
    auto status = readFile(path, fileBytes);
    if (!status) return status;
    if (image.sliceOffset > fileBytes.size() ||
        image.sliceSize > fileBytes.size() - image.sliceOffset) {
        return invalid("ARM32 selected slice exceeds executable bounds");
    }
    const auto slice = std::span<const uint8_t>(fileBytes).subspan(
        static_cast<size_t>(image.sliceOffset), static_cast<size_t>(image.sliceSize));

    uint32_t preferredBase = std::numeric_limits<uint32_t>::max();
    uint32_t entryAddress = 0;
    bool entryResolved = false;

    struct ProtectionRecord {
        uint32_t address;
        uint32_t size;
        MemoryAccess access;
    };
    std::vector<ProtectionRecord> protections;

    for (const auto& segment : image.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
        if (segment.virtualAddress > std::numeric_limits<uint32_t>::max() ||
            segment.virtualSize > std::numeric_limits<uint32_t>::max() ||
            segment.fileOffset > std::numeric_limits<uint32_t>::max() ||
            segment.fileSize > std::numeric_limits<uint32_t>::max()) {
            return invalid("ARM32 segment contains a value outside the 32-bit address model");
        }
        if (segment.fileSize > segment.virtualSize) {
            return invalid("ARM32 segment file size exceeds virtual size");
        }

        const uint32_t vmAddress = static_cast<uint32_t>(segment.virtualAddress);
        const uint32_t vmSize = static_cast<uint32_t>(segment.virtualSize);
        if ((vmAddress & (GuestAddressSpace::kPageSize - 1U)) != 0) {
            return invalid("ARM32 segment virtual address is not page aligned");
        }
        const uint32_t mappedSize = alignUp(vmSize, GuestAddressSpace::kPageSize);
        if (mappedSize == 0) return invalid("ARM32 segment mapping size overflows");

        MemoryAccess finalAccess = accessFromVmProtection(segment.initialProtection);
        MemoryAccess loadAccess = finalAccess | MemoryAccess::Write;
        if (!hasAccess(loadAccess, MemoryAccess::Read)) loadAccess = loadAccess | MemoryAccess::Read;
        status = memory_.map(vmAddress, mappedSize, loadAccess);
        if (!status) return status;
        protections.push_back({vmAddress, mappedSize, finalAccess});
        preferredBase = std::min(preferredBase, vmAddress);

        if (segment.fileSize != 0) {
            if (segment.fileOffset > slice.size() ||
                segment.fileSize > slice.size() - segment.fileOffset) {
                return invalid("ARM32 segment source range exceeds selected slice");
            }
            status = memory_.write(vmAddress,
                slice.subspan(static_cast<size_t>(segment.fileOffset),
                              static_cast<size_t>(segment.fileSize)));
            if (!status) return status;
        }

        if (!entryResolved && image.entryPointOffset.has_value() &&
            *image.entryPointOffset >= segment.fileOffset &&
            *image.entryPointOffset < segment.fileOffset + segment.fileSize) {
            const uint64_t delta = *image.entryPointOffset - segment.fileOffset;
            const uint64_t runtime = segment.virtualAddress + delta;
            if (runtime > std::numeric_limits<uint32_t>::max()) {
                return invalid("ARM32 entry point exceeds 32-bit address space");
            }
            entryAddress = static_cast<uint32_t>(runtime);
            entryResolved = true;
        }
    }

    if (preferredBase == std::numeric_limits<uint32_t>::max()) {
        return invalid("ARM32 executable has no materializable segment");
    }
    if (!entryResolved) return invalid("ARM32 entry point is outside file-backed segments");

    for (const auto& protection : protections) {
        status = memory_.protect(protection.address, protection.size, protection.access);
        if (!status) return status;
    }

    out.image = image;
    out.entryAddress = entryAddress;
    out.preferredBaseAddress = preferredBase;
    return core::Status::ok();
}

core::Status ImageLoader::reserveStack(uint32_t requestedSize, InitialStack& out,
                                       uint32_t preferredTop) {
    out = {};
    if (requestedSize == 0) requestedSize = 8U * 1024U * 1024U;
    requestedSize = alignUp(requestedSize, GuestAddressSpace::kPageSize);
    if (requestedSize == 0 || preferredTop < requestedSize + GuestAddressSpace::kPageSize) {
        return invalid("ARM32 stack reservation is invalid");
    }

    const auto existing = memory_.regions();
    uint32_t top = preferredTop & ~(GuestAddressSpace::kPageSize - 1U);
    while (top > requestedSize + GuestAddressSpace::kPageSize) {
        const uint32_t base = top - requestedSize;
        bool collision = false;
        uint32_t nextTop = base;
        for (const auto& region : existing) {
            if (!overlaps(base, requestedSize, region)) continue;
            collision = true;
            nextTop = region.address & ~(GuestAddressSpace::kPageSize - 1U);
            break;
        }
        if (!collision) {
            auto mapStatus = memory_.map(base, requestedSize,
                                         MemoryAccess::Read | MemoryAccess::Write);
            if (!mapStatus) return mapStatus;
            out.base = base;
            out.size = requestedSize;
            out.stackPointer = top - 16U;
            return core::Status::ok();
        }
        if (nextTop >= top) break;
        top = nextTop;
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "unable to reserve a collision-free ARM32 stack");
}

}  // namespace mosaic::legacy32
