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

inline const exec::AArch64GuestMemoryRegion* findGuestRegion(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    size_t length, exec::GuestMemoryAccess required) noexcept {
    const auto& regions = frame.memory;
    const auto matches = [&](const exec::AArch64GuestMemoryRegion& region) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, required) ||
            address < region.guestBase) {
            return false;
        }
        const uint64_t offset = address - region.guestBase;
        return offset <= region.size &&
               length <= region.size - static_cast<size_t>(offset);
    };
    if (frame.memorySortedDisjoint && regions.size() > 8) {
        const auto next = std::upper_bound(
            regions.begin(), regions.end(), address,
            [](uint64_t value, const exec::AArch64GuestMemoryRegion& region) {
                return value < region.guestBase;
            });
        if (next == regions.begin()) return nullptr;
        const auto& candidate = *(next - 1);
        return matches(candidate) ? &candidate : nullptr;
    }
    for (const auto& region : regions) {
        if (matches(region)) return &region;
    }
    return nullptr;
}

inline const uint8_t* readableGuestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t length) noexcept {
    if (const auto* region = findGuestRegion(
            frame, address, length, exec::GuestMemoryAccess::Read);
        region != nullptr) {
        return region->hostBase + static_cast<size_t>(address - region->guestBase);
    }
    if (exec::isHostReadableRange(address, length)) {
        return reinterpret_cast<const uint8_t*>(address);
    }
    return nullptr;
}

inline uint8_t* writableGuestBytes(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t length) noexcept {
    if (const auto* region = findGuestRegion(
            frame, address, length, exec::GuestMemoryAccess::Write);
        region != nullptr) {
        return region->hostBase + static_cast<size_t>(address - region->guestBase);
    }
    if (exec::isHostWritableRange(address, length)) {
        return reinterpret_cast<uint8_t*>(address);
    }
    return nullptr;
}

inline std::string translateGuestHostPath(std::string path) {
    // Foundation exposes POSIX-looking absolute paths for host drives
    // (/C:/...), so translated Darwin guests satisfy DVTFilePath and other
    // isAbsolutePath checks. Host Win32 file APIs consume the drive form.
    if (path.size() >= 3 && path[0] == '/' &&
        ((path[1] >= 'A' && path[1] <= 'Z') ||
         (path[1] >= 'a' && path[1] <= 'z')) &&
        path[2] == ':') {
        path.erase(0, 1);
    }
    return path;
}

inline bool guestCStringLabelIsPath(std::string_view label) {
    if (label.find("path") != std::string_view::npos) return true;
    constexpr std::string_view kPathLabels[] = {
        "rename source", "rename destination", "renameat source",
        "renameat destination", "link source", "link destination",
        "symlink target", "copyfile source", "copyfile destination",
        "mktemp template", "glob pattern", "mkdirat"};
    for (const auto candidate : kPathLabels) {
        if (label == candidate) return true;
    }
    return false;
}

inline core::Status readGuestCString(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out, std::string_view label,
    size_t maximumLength = 1U << 20) {
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is null");
    }
    const auto* region = findGuestRegion(
        frame, address, 1, exec::GuestMemoryAccess::Read);
    if (region != nullptr) {
        const uint64_t offset = address - region->guestBase;
        if (offset < region->size) {
            const size_t available =
                region->size - static_cast<size_t>(offset);
            const size_t limit = std::min(available, maximumLength);
            const auto* start = reinterpret_cast<const char*>(
                region->hostBase + static_cast<size_t>(offset));
            if (const void* end = std::memchr(start, '\0', limit);
                end != nullptr) {
                out.assign(start, static_cast<const char*>(end));
                if (guestCStringLabelIsPath(label)) {
                    out = translateGuestHostPath(std::move(out));
                }
                return core::Status::ok();
            }
        }
    }
    return core::Status::error(core::StatusCode::InvalidFormat,
                               std::string(label) + " is outside readable guest memory");
}

inline bool nextReadableGuestChunk(const exec::AArch64GuestServiceCallFrame& frame,
                                   uint64_t address, size_t maximumLength, const uint8_t*& bytes,
                                   size_t& length) noexcept {
    bytes = nullptr;
    length = 0;
    const auto* region = findGuestRegion(
        frame, address, 1, exec::GuestMemoryAccess::Read);
    if (region == nullptr) return false;
    const uint64_t offset64 = address - region->guestBase;
    if (offset64 >= region->size) return false;
    const size_t offset = static_cast<size_t>(offset64);
    length = std::min(maximumLength, region->size - offset);
    if (length == 0) return false;
    bytes = region->hostBase + offset;
    return true;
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
