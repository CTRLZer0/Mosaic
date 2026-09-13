// Mosaic — shared guest-memory helpers for Win32 provider adapters.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64GuestExecutor.h>

namespace mosaic::runtime::detail {

inline const uint8_t* readableGuestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t length) noexcept {
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || length > region.size - static_cast<size_t>(offset)) {
            continue;
        }
        return region.hostBase + static_cast<size_t>(offset);
    }
    return nullptr;
}

inline uint8_t* writableGuestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t length) noexcept {
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Write) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || length > region.size - static_cast<size_t>(offset)) {
            continue;
        }
        return region.hostBase + static_cast<size_t>(offset);
    }
    return nullptr;
}

inline core::Status readGuestCString(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out, std::string_view label,
    size_t maximumLength = 1U << 20) {
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is null");
    }
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset >= region.size) continue;
        const size_t available = region.size - static_cast<size_t>(offset);
        const size_t limit = std::min(available, maximumLength);
        const auto* start = reinterpret_cast<const char*>(
            region.hostBase + static_cast<size_t>(offset));
        const void* end = std::memchr(start, '\0', limit);
        if (end == nullptr) break;
        out.assign(start, static_cast<const char*>(end));
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::InvalidFormat,
                               std::string(label) +
                                   " is outside readable guest memory");
}


inline core::Status copyGuestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t length, std::vector<uint8_t>& out,
    std::string_view label) {
    out.clear();
    out.reserve(length);
    uint64_t cursor = address;
    size_t remaining = length;
    while (remaining != 0) {
        const exec::AArch64GuestMemoryRegion* selected = nullptr;
        for (const auto& region : frame.memory) {
            if (region.hostBase == nullptr ||
                !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
                cursor < region.guestBase) continue;
            const uint64_t offset = cursor - region.guestBase;
            if (offset < region.size) { selected = &region; break; }
        }
        if (selected == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                std::string(label) + " crosses unmapped guest memory");
        }
        const size_t offset = static_cast<size_t>(cursor - selected->guestBase);
        const size_t chunk = std::min(remaining, selected->size - offset);
        out.insert(out.end(), selected->hostBase + offset,
                   selected->hostBase + offset + chunk);
        cursor += chunk;
        remaining -= chunk;
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
