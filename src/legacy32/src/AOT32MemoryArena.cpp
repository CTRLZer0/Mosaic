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
}

core::Status AOT32MemoryArena::populate(const GuestAddressSpace& source) {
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

    return core::Status::ok();
}

}  // namespace mosaic::legacy32
