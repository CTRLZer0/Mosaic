// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <limits>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::runtime::detail {

inline exec::GuestMemoryAccess guestAccessForProtection(int32_t protection) {
    auto access = static_cast<exec::GuestMemoryAccess>(0);
    if ((protection & 1) != 0) access = access | exec::GuestMemoryAccess::Read;
    if ((protection & 2) != 0) access = access | exec::GuestMemoryAccess::Write;
    if ((protection & 4) != 0) access = access | exec::GuestMemoryAccess::Execute;
    return access;
}

inline core::Status appendImageMemoryRegions(
    const loader::MappedImage& image,
    std::vector<exec::AArch64GuestMemoryRegion>& regions) {
    for (const auto& segment : image.info().segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
        if (segment.virtualSize > std::numeric_limits<size_t>::max()) {
            return core::Status::error(core::StatusCode::Unsupported,
                "guest segment is too large for the host address space");
        }        const auto runtime = image.runtimeAddressForVMAddress(segment.virtualAddress);
        if (!runtime.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                "guest segment has no mapped runtime address");
        }
        regions.push_back({
            *runtime, reinterpret_cast<uint8_t*>(*runtime),
            static_cast<size_t>(segment.virtualSize),
            guestAccessForProtection(segment.initialProtection)});
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
