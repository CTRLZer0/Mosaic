/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/ImageLoader.h>

#include <mosaic/legacy32/Dyld32Rebaser.h>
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

    status = loader::MachO32FunctionStarts::decode(path, image);
    if (!status) return status;

    std::optional<loader::Arm32InitialThreadState> threadState;
    status = loader::MachO32ThreadState::decode(path, image, threadState);
    if (!status) return status;

    status = materialize(path, image, out);
    if (!status) return status;

    if (threadState.has_value()) {
        out.initialThreadState = convertThreadState(*threadState);
        out.entryAddress = threadState->pc;
    } else {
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

    // Main executables are currently materialized at their preferred VM
    // addresses, so the active slide is zero. Running the classic dyld opcode
    // stream here still validates it and, more importantly, fixes the ordering
    // contract: all rebasing happens while segments are writable and before
    // pointer-bearing ObjC/initializer metadata is consumed. Dependency loading
    // can later pass a non-zero slide through the same rebaser without changing
    // those consumers.
    status = Dyld32Rebaser::apply(path, image, memory_, 0, nullptr);
    if (!status) return status;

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
    constexpr uint32_t page = GuestAddressSpace::kPageSize;
    constexpr MemoryAccess noAccess = static_cast<MemoryAccess>(0);

    if (requestedSize == 0) requestedSize = 8U * 1024U * 1024U;
    requestedSize = alignUp(requestedSize, page);
    if (requestedSize == 0) return invalid("ARM32 stack reservation size overflows");

    const uint64_t total64 = static_cast<uint64_t>(requestedSize) + 2U * page;
    if (total64 > std::numeric_limits<uint32_t>::max()) {
        return invalid("ARM32 guarded stack exceeds 32-bit size range");
    }
    const uint32_t total = static_cast<uint32_t>(total64);
    uint32_t top = preferredTop & ~(page - 1U);
    if (top <= total) return invalid("ARM32 stack reservation is invalid");

    const auto existing = memory_.regions();
    while (top > total) {
        const uint32_t guardLow = top - total;
        const uint32_t stackBase = guardLow + page;
        const uint32_t guardHigh = stackBase + requestedSize;

        bool collision = false;
        uint32_t nextTop = guardLow;
        for (const auto& region : existing) {
            if (!overlaps(guardLow, total, region)) continue;
            collision = true;
            nextTop = region.address & ~(page - 1U);
            break;
        }
        if (!collision) {
            auto status = memory_.map(guardLow, page, noAccess);
            if (!status) return status;

            status = memory_.map(stackBase, requestedSize,
                                 MemoryAccess::Read | MemoryAccess::Write);
            if (!status) {
                (void)memory_.unmap(guardLow, page);
                return status;
            }

            status = memory_.map(guardHigh, page, noAccess);
            if (!status) {
                (void)memory_.unmap(stackBase, requestedSize);
                (void)memory_.unmap(guardLow, page);
                return status;
            }

            out.guardLow = guardLow;
            out.base = stackBase;
            out.size = requestedSize;
            out.guardHigh = guardHigh;
            out.stackPointer = guardHigh - 16U;
            return core::Status::ok();
        }
        if (nextTop >= top) break;
        top = nextTop;
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "unable to reserve a collision-free guarded ARM32 stack");
}

}  // namespace mosaic::legacy32
