/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <ImageLoader.h>

#include <ImageMaterializer.h>
#include <mosaic/loader/MachO32FunctionStarts.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32LegacyProfile.h>
#include <mosaic/loader/MachO32ThreadState.h>

#include <algorithm>
#include <cstdint>
#include <limits>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    const uint64_t rounded = (static_cast<uint64_t>(value) + alignment - 1U) &
                             ~static_cast<uint64_t>(alignment - 1U);
    return rounded <= std::numeric_limits<uint32_t>::max()
        ? static_cast<uint32_t>(rounded)
        : 0U;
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

    status = loader::MachO32LegacyProfile::validate(path, image);
    if (!status) return status;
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
    } else if (image.entryPointStackSize.has_value()) {
        Arm32State initial;
        initial.pc = out.entryAddress;
        initial.setThumb((*image.entryPointOffset & 1U) != 0U);
        out.initialThreadState = initial;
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
    MaterializedImage prepared;
    auto status = ImageMaterializer::prepare(path, image, memory_, 0, prepared);
    if (!status) return status;
    if (!prepared.entryAddress.has_value()) {
        ImageMaterializer::rollback(memory_, prepared);
        return invalid("ARM32 executable has no materialized entry point");
    }

    status = ImageMaterializer::finalizeProtections(memory_, prepared);
    if (!status) {
        ImageMaterializer::rollback(memory_, prepared);
        return status;
    }

    out.image = prepared.image;
    out.entryAddress = *prepared.entryAddress;
    out.preferredBaseAddress = prepared.preferredBaseAddress;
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
