/*
 * Mosaic — direct guest-memory arena for AOT32.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32MemoryArena.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <vector>

#include <sys/mman.h>
#include <unistd.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status internal(const char* message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

constexpr uint8_t kHostRead = 1U << 0U;
constexpr uint8_t kHostWrite = 1U << 1U;

int nativeProtection(uint8_t permissions) {
    int protection = PROT_NONE;
    if ((permissions & kHostRead) != 0) protection |= PROT_READ;
    if ((permissions & kHostWrite) != 0) protection |= PROT_WRITE;
    return protection;
}

uint64_t alignDown(uint64_t value, uint64_t alignment) {
    return value & ~(alignment - 1U);
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

bool rangeFits32(uint32_t address, size_t size) {
    if (size == 0U) return false;
    if (size > std::numeric_limits<uint32_t>::max()) return false;
    return static_cast<uint64_t>(address) + static_cast<uint64_t>(size) <=
           GuestAddressSpace::kAddressSpaceSize;
}

core::Status protectRange(uint8_t* base,
                          uint64_t byteOffset,
                          uint64_t byteSize,
                          int protection) {
    if (byteSize == 0) return core::Status::ok();
    if (byteOffset > std::numeric_limits<size_t>::max() ||
        byteSize > std::numeric_limits<size_t>::max()) {
        return invalid("AOT32 arena host protection range exceeds size_t");
    }
    if (::mprotect(base + static_cast<size_t>(byteOffset),
                   static_cast<size_t>(byteSize), protection) != 0) {
        return internal("unable to change AOT32 guest-arena page protection");
    }
    return core::Status::ok();
}

}  // namespace

AOT32MemoryArena::~AOT32MemoryArena() {
    release();
}

core::Status AOT32MemoryArena::reserve() {
    if (base_ != nullptr) return core::Status::ok();
    if (sizeof(void*) < 8) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 direct guest arena requires a 64-bit host process");
    }

    const long pageSize = ::sysconf(_SC_PAGESIZE);
    if (pageSize <= 0 || (static_cast<uint64_t>(pageSize) &
                          (static_cast<uint64_t>(pageSize) - 1U)) != 0) {
        return internal("unable to determine a power-of-two host page size");
    }
    hostPageSize_ = static_cast<size_t>(pageSize);

#if defined(MAP_ANONYMOUS)
    constexpr int anonymousFlag = MAP_ANONYMOUS;
#elif defined(MAP_ANON)
    constexpr int anonymousFlag = MAP_ANON;
#else
    return core::Status::error(core::StatusCode::Unsupported,
                               "AOT32 direct guest arena requires anonymous mmap support");
#endif

    void* reservation = ::mmap(nullptr,
                               static_cast<size_t>(GuestAddressSpace::kAddressSpaceSize),
                               PROT_NONE,
                               MAP_PRIVATE | anonymousFlag,
                               -1,
                               0);
    if (reservation == MAP_FAILED) {
        base_ = nullptr;
        hostPageSize_ = 0;
        return internal("unable to reserve the 4-GiB AOT32 guest virtual-address arena");
    }
    base_ = static_cast<uint8_t*>(reservation);
    return core::Status::ok();
}

void AOT32MemoryArena::release() {
    if (base_ != nullptr) {
        (void)::munmap(base_, static_cast<size_t>(GuestAddressSpace::kAddressSpaceSize));
        base_ = nullptr;
    }
    hostPageSize_ = 0;
    regions_.clear();
}

core::Status AOT32MemoryArena::populate(const GuestAddressSpace& source) {
    // populate() defines a complete generation snapshot. Re-reserving avoids
    // retaining stale bytes or host-page permissions if a caller reuses the
    // object for another guest generation.
    if (base_ != nullptr) release();
    auto status = reserve();
    if (!status) return status;

    const auto regions = source.regions();
    const uint64_t hostPage = hostPageSize_;
    const uint64_t hostPageCount =
        GuestAddressSpace::kAddressSpaceSize / hostPage;
    if (hostPageCount > std::numeric_limits<size_t>::max()) {
        return invalid("AOT32 host permission table exceeds size_t");
    }

    // iOS ARM32 historically uses smaller guest pages than modern iOS hosts can
    // use. Track permission union per host page so adjacent guest mappings do
    // not accidentally downgrade each other when mprotect() operates at the
    // larger host granularity. This arena is still isolated to one guest and is
    // never host-executable.
    std::vector<uint8_t> hostPermissions(static_cast<size_t>(hostPageCount), 0);

    for (const auto& region : regions) {
        if (region.size == 0) continue;
        if (hasAccess(region.access, MemoryAccess::Write) &&
            hasAccess(region.access, MemoryAccess::Execute)) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "AOT32 rejects writable+executable guest mappings; self-modifying/JIT code is unsupported");
        }

        const uint64_t begin = alignDown(region.address, hostPage);
        const uint64_t rawEnd = static_cast<uint64_t>(region.address) + region.size;
        if (rawEnd > GuestAddressSpace::kAddressSpaceSize) {
            return invalid("AOT32 guest region exceeds the 32-bit address space");
        }
        const uint64_t end = alignUp(rawEnd, hostPage);
        if (end > GuestAddressSpace::kAddressSpaceSize || end < begin) {
            return invalid("AOT32 guest region host-page rounding overflows");
        }

        uint8_t permissions = 0;
        // Guest executable source bytes are ordinary host-readable data. They
        // are translated ahead of time and never executed from this arena.
        if (hasAccess(region.access, MemoryAccess::Read) ||
            hasAccess(region.access, MemoryAccess::Execute)) {
            permissions |= kHostRead;
        }
        if (hasAccess(region.access, MemoryAccess::Write)) {
            permissions |= kHostRead | kHostWrite;
        }

        for (uint64_t offset = begin; offset < end; offset += hostPage) {
            hostPermissions[static_cast<size_t>(offset / hostPage)] |= permissions;
        }
    }

    // Temporarily make all mapped host pages writable so the canonical guest
    // bytes can be copied in one pass. PROT_EXEC is never requested.
    size_t page = 0;
    while (page < hostPermissions.size()) {
        while (page < hostPermissions.size() && hostPermissions[page] == 0) ++page;
        if (page == hostPermissions.size()) break;
        const size_t beginPage = page;
        while (page < hostPermissions.size() && hostPermissions[page] != 0) ++page;
        const uint64_t offset = static_cast<uint64_t>(beginPage) * hostPage;
        const uint64_t size = static_cast<uint64_t>(page - beginPage) * hostPage;
        status = protectRange(base_, offset, size, PROT_READ | PROT_WRITE);
        if (!status) return status;
    }

    for (const auto& region : regions) {
        if (region.size == 0) continue;
        if (!hasAccess(region.access, MemoryAccess::Read) &&
            !hasAccess(region.access, MemoryAccess::Execute)) {
            continue;
        }
        GuestAddressSpace::ReadLease lease;
        status = source.pinRead(region.address, region.size, lease);
        if (!status) return status;
        std::memcpy(base_ + region.address, lease.bytes().data(), lease.bytes().size());
    }

    // Apply the final host-page union. Adjacent 4-KiB guest regions can share a
    // 16-KiB host page on current Apple hardware; the union avoids clobbering a
    // neighbor's access while the AOT sandbox still confines every address to
    // this dedicated 4-GiB arena.
    page = 0;
    while (page < hostPermissions.size()) {
        const uint8_t permissions = hostPermissions[page];
        const size_t beginPage = page;
        while (page < hostPermissions.size() && hostPermissions[page] == permissions) ++page;
        if (permissions == 0) continue;
        const uint64_t offset = static_cast<uint64_t>(beginPage) * hostPage;
        const uint64_t size = static_cast<uint64_t>(page - beginPage) * hostPage;
        status = protectRange(base_, offset, size, nativeProtection(permissions));
        if (!status) return status;
    }

    // Preserve the guest-granular permissions separately from the host-page
    // union. Runtime services validate against this table so a writable neighbor
    // sharing a 16-KiB host page never grants writes to a guest read-only region.
    regions_ = regions;
    return core::Status::ok();
}


core::Status AOT32MemoryArena::mapDataRegion(uint32_t address, uint32_t size,
                                             MemoryAccess access) {
    if (size == 0U) return invalid("AOT32 dynamic data mapping is empty");
    auto status = reserve();
    if (!status) return status;
    if (hasAccess(access, MemoryAccess::Execute)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 dynamic data mappings cannot be executable");
    }
    if (hostPageSize_ == 0 || (address % hostPageSize_) != 0 ||
        (size % hostPageSize_) != 0 || !rangeFits32(address, size)) {
        return invalid("AOT32 dynamic data mapping must be host-page aligned");
    }

    const uint64_t end = static_cast<uint64_t>(address) + size;
    for (const auto& region : regions_) {
        const uint64_t regionEnd = static_cast<uint64_t>(region.address) + region.size;
        if (address < regionEnd && region.address < end) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT32 dynamic data mapping overlaps an existing guest region");
        }
    }

    // Zero the new guest allocation before installing its final permissions.
    status = protectRange(base_, address, size, PROT_READ | PROT_WRITE);
    if (!status) return status;
    std::memset(base_ + address, 0, size);

    uint8_t hostPermissions = 0;
    if (hasAccess(access, MemoryAccess::Read)) hostPermissions |= kHostRead;
    if (hasAccess(access, MemoryAccess::Write)) hostPermissions |= kHostRead | kHostWrite;
    status = protectRange(base_, address, size, nativeProtection(hostPermissions));
    if (!status) {
        (void)protectRange(base_, address, size, PROT_NONE);
        return status;
    }

    regions_.push_back({address, size, access});
    std::sort(regions_.begin(), regions_.end(),
              [](const MemoryRegionInfo& lhs, const MemoryRegionInfo& rhs) {
                  return lhs.address < rhs.address;
              });
    return core::Status::ok();
}

core::Status AOT32MemoryArena::unmapDataRegion(uint32_t address, uint32_t size) {
    if (base_ == nullptr || size == 0U) {
        return invalid("AOT32 dynamic data unmap is invalid");
    }
    auto it = std::find_if(regions_.begin(), regions_.end(),
                           [&](const MemoryRegionInfo& region) {
                               return region.address == address && region.size == size;
                           });
    if (it == regions_.end()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "AOT32 dynamic data region is not mapped");
    }
    if (hasAccess(it->access, MemoryAccess::Execute)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 executable image mappings cannot be dynamically unmapped");
    }
    if ((address % hostPageSize_) != 0 || (size % hostPageSize_) != 0) {
        return invalid("AOT32 dynamic data unmap is not host-page aligned");
    }
    auto status = protectRange(base_, address, size, PROT_READ | PROT_WRITE);
    if (!status) return status;
    std::memset(base_ + address, 0, size);
    status = protectRange(base_, address, size, PROT_NONE);
    if (!status) return status;
    regions_.erase(it);
    return core::Status::ok();
}

const MemoryRegionInfo* AOT32MemoryArena::findRegion(uint32_t address,
                                                      size_t size) const {
    if (base_ == nullptr || !rangeFits32(address, size)) return nullptr;
    const uint64_t end = static_cast<uint64_t>(address) + size;
    for (const auto& region : regions_) {
        const uint64_t regionEnd = static_cast<uint64_t>(region.address) + region.size;
        if (address >= region.address && end <= regionEnd) return &region;
    }
    return nullptr;
}

core::Status AOT32MemoryArena::validate(uint32_t address, size_t size,
                                        MemoryAccess access) const {
    if (size == 0U) return core::Status::ok();
    const MemoryRegionInfo* region = findRegion(address, size);
    if (region == nullptr || !hasAccess(region->access, access)) {
        return invalid("AOT32 arena range does not satisfy requested guest access");
    }
    return core::Status::ok();
}

core::Status AOT32MemoryArena::read(uint32_t address,
                                    std::span<uint8_t> out) const {
    if (out.empty()) return core::Status::ok();
    auto status = validate(address, out.size(), MemoryAccess::Read);
    if (!status) return status;
    std::memcpy(out.data(), base_ + address, out.size());
    return core::Status::ok();
}

core::Status AOT32MemoryArena::write(uint32_t address,
                                     std::span<const uint8_t> data) {
    if (data.empty()) return core::Status::ok();
    auto status = validate(address, data.size(), MemoryAccess::Write);
    if (!status) return status;
    std::memcpy(base_ + address, data.data(), data.size());
    return core::Status::ok();
}

core::Status AOT32MemoryArena::readCString(uint32_t address,
                                           size_t maximumBytes,
                                           std::string& out) const {
    out.clear();
    if (maximumBytes == 0U || !rangeFits32(address, maximumBytes)) {
        return invalid("AOT32 arena C string range is invalid");
    }
    const MemoryRegionInfo* region = findRegion(address, 1U);
    if (region == nullptr || !hasAccess(region->access, MemoryAccess::Read)) {
        return invalid("AOT32 arena C string starts in unreadable guest memory");
    }

    const uint64_t regionEnd = static_cast<uint64_t>(region->address) + region->size;
    const size_t available = static_cast<size_t>(regionEnd - address);
    const size_t limit = std::min(maximumBytes, available);
    const char* begin = reinterpret_cast<const char*>(base_ + address);
    const char* terminator = static_cast<const char*>(std::memchr(begin, '\0', limit));
    if (terminator == nullptr) {
        return invalid("AOT32 arena C string is not terminated in the validated region");
    }
    out.assign(begin, terminator);
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
