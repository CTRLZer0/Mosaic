/*
 * Mosaic — reusable guest virtual-address registry and static layout planner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/GuestAddressSpace.h>

#include <algorithm>
#include <limits>

namespace mosaic::exec {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool powerOfTwo(uint64_t value) {
    return value != 0 && (value & (value - 1U)) == 0U;
}

bool alignUp(uint64_t value, uint64_t alignment, uint64_t& out) {
    if (!powerOfTwo(alignment) ||
        value > std::numeric_limits<uint64_t>::max() - (alignment - 1U)) {
        return false;
    }
    out = (value + alignment - 1U) & ~(alignment - 1U);
    return true;
}

core::Status validateInsert(const GuestAddressPolicy& policy,
                            const std::vector<GuestMemoryRegion>& regions,
                            const GuestAddressRange& range) {
    if (range.empty()) return invalid("guest address range is empty");
    if (!policy.contains(range)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest address range exceeds address policy");
    }
    for (const auto& existing : regions) {
        if (range.overlaps(existing.range)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "guest address range overlaps an existing region");
        }
    }
    return core::Status::ok();
}

void insertSorted(std::vector<GuestMemoryRegion>& regions,
                  GuestMemoryRegion region) {
    const auto position = std::lower_bound(
        regions.begin(), regions.end(), region.range.base,
        [](const GuestMemoryRegion& candidate, uint64_t base) {
            return candidate.range.base < base;
        });
    regions.insert(position, region);
}

}  // namespace

bool GuestAddressRange::endExclusive(uint64_t& out) const noexcept {
    if (size == 0 || base > std::numeric_limits<uint64_t>::max() - size) {
        return false;
    }
    out = base + size;
    return true;
}

bool GuestAddressRange::overlaps(const GuestAddressRange& other) const noexcept {
    uint64_t end = 0;
    uint64_t otherEnd = 0;
    if (!endExclusive(end) || !other.endExclusive(otherEnd)) return true;
    return base < otherEnd && other.base < end;
}

bool GuestAddressPolicy::contains(const GuestAddressRange& range) const noexcept {
    if (virtualAddressBits == 0 || virtualAddressBits > 64 || range.empty()) return false;
    uint64_t end = 0;
    if (!range.endExclusive(end)) return false;
    if (virtualAddressBits == 64) return true;

    const uint64_t limit = uint64_t{1} << virtualAddressBits;
    if (lowCanonicalHalfOnly) {
        const uint64_t lowLimit = uint64_t{1} << (virtualAddressBits - 1U);
        return range.base < lowLimit && end <= lowLimit;
    }
    return range.base < limit && end <= limit;
}

core::Status GuestAddressLayoutPlanner::create(GuestAddressPolicy policy,
                                               uint64_t allocationBase,
                                               GuestAddressLayoutPlanner& out) {
    GuestAddressRange anchor{allocationBase, 1};
    if (!policy.contains(anchor)) {
        return invalid("guest layout allocation base exceeds address policy");
    }
    GuestAddressLayoutPlanner planner;
    planner.policy_ = policy;
    planner.allocationBase_ = allocationBase;
    out = std::move(planner);
    return core::Status::ok();
}

core::Status GuestAddressLayoutPlanner::reserve(uint64_t guestBase,
                                                uint64_t size,
                                                GuestMemoryRegionKind kind,
                                                GuestAddressRange* range) {
    GuestAddressRange requested{guestBase, size};
    auto status = validateInsert(policy_, regions_, requested);
    if (!status) return status;
    insertSorted(regions_, {requested, kind});
    if (range != nullptr) *range = requested;
    return core::Status::ok();
}

core::Status GuestAddressLayoutPlanner::allocate(uint64_t size,
                                                 uint64_t alignment,
                                                 GuestMemoryRegionKind kind,
                                                 GuestAddressRange& range) {
    if (size == 0 || !powerOfTwo(alignment)) {
        return invalid("guest layout allocation size/alignment is invalid");
    }

    uint64_t cursor = 0;
    if (!alignUp(allocationBase_, alignment, cursor)) {
        return invalid("guest layout allocation base alignment overflows");
    }

    for (const auto& region : regions_) {
        uint64_t candidateEnd = 0;
        if (cursor <= std::numeric_limits<uint64_t>::max() - size) {
            candidateEnd = cursor + size;
            if (candidateEnd <= region.range.base) {
                GuestAddressRange candidate{cursor, size};
                if (policy_.contains(candidate)) {
                    insertSorted(regions_, {candidate, kind});
                    range = candidate;
                    return core::Status::ok();
                }
            }
        }
        uint64_t regionEnd = 0;
        if (!region.range.endExclusive(regionEnd) ||
            !alignUp(regionEnd, alignment, cursor)) {
            return invalid("guest layout region end overflows");
        }
    }

    GuestAddressRange candidate{cursor, size};
    if (!policy_.contains(candidate)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest layout has no address range large enough");
    }
    insertSorted(regions_, {candidate, kind});
    range = candidate;
    return core::Status::ok();
}

core::Status GuestAddressSpace::create(const GuestAddressBias& bias,
                                       GuestAddressPolicy policy,
                                       GuestAddressSpace& out) {
    if (policy.virtualAddressBits == 0 || policy.virtualAddressBits > 64) {
        return invalid("guest address policy has an invalid virtual-address width");
    }
    GuestAddressSpace space;
    space.bias_ = bias;
    space.policy_ = policy;
    out = std::move(space);
    return core::Status::ok();
}

core::Status GuestAddressSpace::registerGuestRegion(
    uint64_t guestBase, uint64_t size, GuestMemoryRegionKind kind,
    GuestAddressRange* registeredRange) {
    GuestAddressRange range{guestBase, size};
    auto status = validateInsert(policy_, regions_, range);
    if (!status) return status;
    insertSorted(regions_, {range, kind});
    if (registeredRange != nullptr) *registeredRange = range;
    return core::Status::ok();
}

core::Status GuestAddressSpace::registerHostRegion(
    const void* hostBase, size_t size, GuestMemoryRegionKind kind,
    GuestAddressRange* registeredRange) {
    if (hostBase == nullptr || size == 0) {
        return invalid("guest host-backed region is empty");
    }
    const uint64_t guestBase = bias_.guestAddress(
        reinterpret_cast<uintptr_t>(hostBase));
    return registerGuestRegion(guestBase, static_cast<uint64_t>(size), kind,
                               registeredRange);
}

}  // namespace mosaic::exec
