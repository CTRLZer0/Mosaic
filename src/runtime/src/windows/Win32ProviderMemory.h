// Mosaic — shared guest-memory helpers for Win32 provider adapters.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32) || defined(MOSAIC_TEST_WIN32_PROVIDER_MEMORY)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <stdexcept>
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
    if (exec::isHostReadableRange(address, length)) {
        return reinterpret_cast<const uint8_t*>(address);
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
    if (exec::isHostWritableRange(address, length)) {
        return reinterpret_cast<uint8_t*>(address);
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
                               std::string(label) + " is outside readable guest memory");
}

inline bool nextReadableGuestChunk(const exec::AArch64GuestServiceCallFrame& frame,
                                   uint64_t address, size_t maximumLength, const uint8_t*& bytes,
                                   size_t& length) noexcept {
    bytes = nullptr;
    length = 0;
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase)
            continue;
        const uint64_t offset64 = address - region.guestBase;
        if (offset64 >= region.size)
            continue;
        const size_t offset = static_cast<size_t>(offset64);
        length = std::min(maximumLength, region.size - offset);
        if (length == 0)
            return false;
        bytes = region.hostBase + offset;
        return true;
    }
    return false;
}

inline bool checkedGuestRelativeAddress(uint64_t base, size_t fieldOffset, int64_t delta,
                                        uint64_t& result) noexcept {
    if (fieldOffset > UINT64_MAX - base) return false;
    const uint64_t anchor = base + static_cast<uint64_t>(fieldOffset);
    if (delta >= 0) {
        const uint64_t amount = static_cast<uint64_t>(delta);
        if (amount > UINT64_MAX - anchor) return false;
        result = anchor + amount;
        return true;
    }
    const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1U;
    if (amount > anchor) return false;
    result = anchor - amount;
    return true;
}

inline bool validateReadableGuestRange(const exec::AArch64GuestServiceCallFrame& frame,
                                       uint64_t address, size_t length) noexcept {
    uint64_t cursor = address;
    size_t remaining = length;
    while (remaining != 0) {
        const uint8_t* bytes = nullptr;
        size_t chunk = 0;
        if (!nextReadableGuestChunk(frame, cursor, remaining, bytes, chunk))
            return false;
        remaining -= chunk;
        if (remaining == 0)
            return true;
        if (chunk > UINT64_MAX - cursor)
            return false;
        cursor += chunk;
    }
    return true;
}

inline core::Status copyGuestBytes(const exec::AArch64GuestServiceCallFrame& frame,
                                   uint64_t address, size_t length, std::vector<uint8_t>& out,
                                   std::string_view label) {
    out.clear();
    if (!validateReadableGuestRange(frame, address, length)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " crosses unmapped guest memory");
    }
    try {
        out.reserve(length);
        uint64_t cursor = address;
        size_t remaining = length;
        while (remaining != 0) {
            const uint8_t* bytes = nullptr;
            size_t chunk = 0;
            if (!nextReadableGuestChunk(frame, cursor, remaining, bytes, chunk)) {
                out.clear();
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           std::string(label) +
                                               " guest mapping changed during copy");
            }
            out.insert(out.end(), bytes, bytes + chunk);
            remaining -= chunk;
            if (remaining == 0)
                break;
            if (chunk > UINT64_MAX - cursor) {
                out.clear();
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           std::string(label) +
                                               " guest address wrapped during copy");
            }
            cursor += chunk;
        }
    } catch (const std::bad_alloc&) {
        out.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   std::string(label) + " is too large to copy into host memory");
    } catch (const std::length_error&) {
        out.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   std::string(label) + " exceeds the host vector size limit");
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
