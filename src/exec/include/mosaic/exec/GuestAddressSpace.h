/*
 * Mosaic — reusable guest virtual-address registry and static layout planner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates guest-visible memory regions and plans non-overlapping
 * virtual ranges independently of object format and guest OS policy.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/exec/GuestAddressBias.h>

namespace mosaic::exec {

enum class GuestMemoryRegionKind : uint8_t {
    Image,
    Stack,
    Heap,
    TLS,
    ImportBridge,
    Anonymous,
};

struct GuestAddressRange {
    uint64_t base = 0;
    uint64_t size = 0;

    bool empty() const noexcept { return size == 0; }
    bool endExclusive(uint64_t& out) const noexcept;
    bool overlaps(const GuestAddressRange& other) const noexcept;
};

struct GuestAddressPolicy {
    uint8_t virtualAddressBits = 64;
    bool lowCanonicalHalfOnly = false;

    static GuestAddressPolicy x86_64User48() noexcept {
        return {48, true};
    }

    bool contains(const GuestAddressRange& range) const noexcept;
};

struct GuestMemoryRegion {
    GuestAddressRange range;
    GuestMemoryRegionKind kind = GuestMemoryRegionKind::Anonymous;
};

class GuestAddressLayoutPlanner {
public:
    static core::Status create(GuestAddressPolicy policy,
                               uint64_t allocationBase,
                               GuestAddressLayoutPlanner& out);

    core::Status reserve(uint64_t guestBase,
                         uint64_t size,
                         GuestMemoryRegionKind kind,
                         GuestAddressRange* range = nullptr);

    core::Status allocate(uint64_t size,
                          uint64_t alignment,
                          GuestMemoryRegionKind kind,
                          GuestAddressRange& range);

    const GuestAddressPolicy& policy() const noexcept { return policy_; }
    const std::vector<GuestMemoryRegion>& regions() const noexcept { return regions_; }

private:
    GuestAddressPolicy policy_;
    uint64_t allocationBase_ = 0;
    std::vector<GuestMemoryRegion> regions_;
};

class GuestAddressSpace {
public:
    static core::Status create(const GuestAddressBias& bias,
                               GuestAddressPolicy policy,
                               GuestAddressSpace& out);

    core::Status registerGuestRegion(uint64_t guestBase,
                                     uint64_t size,
                                     GuestMemoryRegionKind kind,
                                     GuestAddressRange* registeredRange = nullptr);

    core::Status registerHostRegion(const void* hostBase,
                                    size_t size,
                                    GuestMemoryRegionKind kind,
                                    GuestAddressRange* registeredRange = nullptr);

    const GuestAddressBias& bias() const noexcept { return bias_; }
    const GuestAddressPolicy& policy() const noexcept { return policy_; }
    const std::vector<GuestMemoryRegion>& regions() const noexcept { return regions_; }

private:
    GuestAddressBias bias_;
    GuestAddressPolicy policy_;
    std::vector<GuestMemoryRegion> regions_;
};

}  // namespace mosaic::exec
