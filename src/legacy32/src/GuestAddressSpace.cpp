/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/GuestAddressSpace.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

}  // namespace

bool GuestAddressSpace::rangeFits32(uint32_t address, size_t size) {
    if (size == 0) return false;
    if (size > std::numeric_limits<uint32_t>::max()) return false;
    return static_cast<uint64_t>(address) + static_cast<uint64_t>(size) <= kAddressSpaceSize;
}

GuestAddressSpace::Mapping* GuestAddressSpace::findMappingLocked(uint32_t address, size_t size) {
    if (!rangeFits32(address, size)) return nullptr;
    const uint64_t end = static_cast<uint64_t>(address) + size;
    for (auto& mapping : mappings_) {
        const uint64_t mappingEnd = static_cast<uint64_t>(mapping.address) + mapping.size;
        if (address >= mapping.address && end <= mappingEnd) return &mapping;
    }
    return nullptr;
}

const GuestAddressSpace::Mapping* GuestAddressSpace::findMappingLocked(uint32_t address,
                                                                        size_t size) const {
    if (!rangeFits32(address, size)) return nullptr;
    const uint64_t end = static_cast<uint64_t>(address) + size;
    for (const auto& mapping : mappings_) {
        const uint64_t mappingEnd = static_cast<uint64_t>(mapping.address) + mapping.size;
        if (address >= mapping.address && end <= mappingEnd) return &mapping;
    }
    return nullptr;
}

core::Status GuestAddressSpace::map(uint32_t address, uint32_t size, MemoryAccess access) {
    if (size == 0 || !pageAligned(address) || !pageAligned(size)) {
        return invalid("ARM32 mapping must use non-zero page-aligned address and size");
    }
    if (!rangeFits32(address, size)) return invalid("ARM32 mapping exceeds 32-bit address space");

    std::unique_lock lock(mutex_);
    const uint64_t end = static_cast<uint64_t>(address) + size;
    for (const auto& mapping : mappings_) {
        const uint64_t mappingEnd = static_cast<uint64_t>(mapping.address) + mapping.size;
        if (address < mappingEnd && mapping.address < end) {
            return invalid("ARM32 mapping overlaps an existing guest region");
        }
    }
    if (committedBytes_ > kMaximumCommittedBytes - size) {
        return unsupported("ARM32 committed-memory safety limit exceeded");
    }

    Mapping mapping;
    mapping.address = address;
    mapping.size = size;
    mapping.access = access;
    try {
        mapping.bytes.resize(size, 0);
    } catch (...) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to commit ARM32 guest mapping");
    }
    committedBytes_ += size;
    mappings_.push_back(std::move(mapping));
    std::sort(mappings_.begin(), mappings_.end(), [](const Mapping& lhs, const Mapping& rhs) {
        return lhs.address < rhs.address;
    });
    return core::Status::ok();
}

core::Status GuestAddressSpace::unmap(uint32_t address, uint32_t size) {
    if (size == 0 || !pageAligned(address) || !pageAligned(size)) {
        return invalid("ARM32 unmap must use non-zero page-aligned address and size");
    }
    std::unique_lock lock(mutex_);
    auto it = std::find_if(mappings_.begin(), mappings_.end(), [&](const Mapping& mapping) {
        return mapping.address == address && mapping.size == size;
    });
    if (it == mappings_.end()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "ARM32 unmap requires an exact mapped region");
    }
    committedBytes_ -= it->size;
    mappings_.erase(it);
    return core::Status::ok();
}

core::Status GuestAddressSpace::protect(uint32_t address, uint32_t size, MemoryAccess access) {
    std::unique_lock lock(mutex_);
    Mapping* mapping = findMappingLocked(address, size);
    if (mapping == nullptr || mapping->address != address || mapping->size != size) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "ARM32 protect requires an exact mapped region");
    }
    mapping->access = access;
    return core::Status::ok();
}

core::Status GuestAddressSpace::read(uint32_t address, std::span<uint8_t> out) const {
    if (out.empty()) return core::Status::ok();
    ReadLease lease;
    auto status = pinRead(address, out.size(), lease);
    if (!status) return status;
    std::memcpy(out.data(), lease.bytes().data(), out.size());
    return core::Status::ok();
}

core::Status GuestAddressSpace::write(uint32_t address, std::span<const uint8_t> data) {
    if (data.empty()) return core::Status::ok();
    WriteLease lease;
    auto status = pinWrite(address, data.size(), lease);
    if (!status) return status;
    std::memcpy(lease.bytes().data(), data.data(), data.size());
    return core::Status::ok();
}

core::Status GuestAddressSpace::pinRead(uint32_t address, size_t size, ReadLease& out) const {
    out = {};
    if (size == 0 || !rangeFits32(address, size)) {
        return invalid("ARM32 pinned read range is invalid");
    }
    std::shared_lock lock(mutex_);
    const Mapping* mapping = findMappingLocked(address, size);
    if (mapping == nullptr || !hasAccess(mapping->access, MemoryAccess::Read)) {
        return invalid("ARM32 pinned read crosses an unmapped or unreadable region");
    }
    const size_t offset = static_cast<size_t>(address - mapping->address);
    out = ReadLease(std::move(lock),
                    std::span<const uint8_t>(mapping->bytes.data() + offset, size));
    return core::Status::ok();
}

core::Status GuestAddressSpace::pinWrite(uint32_t address, size_t size, WriteLease& out) {
    out = {};
    if (size == 0 || !rangeFits32(address, size)) {
        return invalid("ARM32 pinned write range is invalid");
    }
    std::unique_lock lock(mutex_);
    Mapping* mapping = findMappingLocked(address, size);
    if (mapping == nullptr || !hasAccess(mapping->access, MemoryAccess::Write)) {
        return invalid("ARM32 pinned write crosses an unmapped or unwritable region");
    }
    const size_t offset = static_cast<size_t>(address - mapping->address);
    out = WriteLease(std::move(lock),
                     std::span<uint8_t>(mapping->bytes.data() + offset, size));
    return core::Status::ok();
}

core::Status GuestAddressSpace::readCString(uint32_t address, size_t maximumBytes,
                                            std::string& out) const {
    out.clear();
    if (maximumBytes == 0 || !rangeFits32(address, maximumBytes)) {
        return invalid("ARM32 C string range is invalid");
    }

    std::shared_lock lock(mutex_);
    const Mapping* mapping = findMappingLocked(address, 1);
    if (mapping == nullptr || !hasAccess(mapping->access, MemoryAccess::Read)) {
        return invalid("ARM32 C string starts in unreadable memory");
    }
    const size_t offset = static_cast<size_t>(address - mapping->address);
    const size_t available = mapping->bytes.size() - offset;
    const size_t limit = std::min(maximumBytes, available);
    const char* begin = reinterpret_cast<const char*>(mapping->bytes.data() + offset);
    const char* terminator = static_cast<const char*>(std::memchr(begin, '\0', limit));
    if (terminator == nullptr) return invalid("ARM32 C string is not terminated in the validated region");
    out.assign(begin, terminator);
    return core::Status::ok();
}

core::Status GuestAddressSpace::validate(uint32_t address, size_t size,
                                         MemoryAccess access) const {
    if (size == 0) return core::Status::ok();
    std::shared_lock lock(mutex_);
    const Mapping* mapping = findMappingLocked(address, size);
    if (mapping == nullptr || !hasAccess(mapping->access, access)) {
        return invalid("ARM32 guest range does not satisfy requested access");
    }
    return core::Status::ok();
}

std::vector<MemoryRegionInfo> GuestAddressSpace::regions() const {
    std::shared_lock lock(mutex_);
    std::vector<MemoryRegionInfo> result;
    result.reserve(mappings_.size());
    for (const auto& mapping : mappings_) {
        result.push_back({mapping.address, mapping.size, mapping.access});
    }
    return result;
}

uint64_t GuestAddressSpace::committedBytes() const {
    std::shared_lock lock(mutex_);
    return committedBytes_;
}

}  // namespace mosaic::legacy32
