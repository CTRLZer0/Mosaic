/*
 * Mosaic — XEC Virtual JIT regions
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECVirtualJIT.h>

#include <algorithm>
#include <exception>
#include <limits>
#include <mutex>

namespace mosaic::exec {
namespace {

[[nodiscard]] bool regionEndsBefore(const XECVirtualJITRegion& region,
                                    uintptr_t address) noexcept {
    return region.end() <= address;
}

[[nodiscard]] bool rangeCovered(const std::vector<XECVirtualJITRegion>& regions,
                                uintptr_t base,
                                uintptr_t end,
                                size_t& firstIndex,
                                size_t& lastIndex) noexcept {
    firstIndex = 0;
    while (firstIndex < regions.size() && regionEndsBefore(regions[firstIndex], base))
        ++firstIndex;
    if (firstIndex == regions.size() || regions[firstIndex].base > base) return false;

    uintptr_t cursor = base;
    lastIndex = firstIndex;
    for (size_t index = firstIndex; index < regions.size() && cursor < end; ++index) {
        const auto& region = regions[index];
        if (region.base > cursor || region.end() <= cursor) return false;
        cursor = std::min(end, region.end());
        lastIndex = index;
    }
    return cursor == end;
}

}  // namespace

XECVirtualJITRegistry::XECVirtualJITRegistry(XECVirtualJITLimits limits)
    : limits_(limits) {}

bool XECVirtualJITRegistry::checkedEnd(uintptr_t base,
                                       size_t length,
                                       uintptr_t& end) noexcept {
    if (base == 0 || length == 0) return false;
    if (length > std::numeric_limits<uintptr_t>::max() - base) return false;
    end = base + static_cast<uintptr_t>(length);
    return end > base;
}

bool XECVirtualJITRegistry::allocateGeneration(uint64_t& generation,
                                               std::string& diagnostic) noexcept {
    if (nextGeneration_ == 0 || nextGeneration_ == std::numeric_limits<uint64_t>::max()) {
        diagnostic = "XEC virtual JIT generation space exhausted";
        return false;
    }
    generation = nextGeneration_++;
    return true;
}

bool XECVirtualJITRegistry::findContainingRegionLocked(uintptr_t base,
                                                       uintptr_t end,
                                                       size_t& index) const noexcept {
    for (size_t current = 0; current < regions_.size(); ++current) {
        const auto& region = regions_[current];
        if (region.base > base) break;
        if (base >= region.base && end <= region.end()) {
            index = current;
            return true;
        }
    }
    return false;
}

void XECVirtualJITRegistry::coalesceLocked() {
    if (regions_.size() < 2) return;
    size_t output = 0;
    for (size_t input = 1; input < regions_.size(); ++input) {
        auto& previous = regions_[output];
        const auto& current = regions_[input];
        if (previous.end() == current.base &&
            previous.guestProtection == current.guestProtection &&
            previous.generation == current.generation &&
            current.length <= std::numeric_limits<size_t>::max() - previous.length) {
            previous.length += current.length;
            continue;
        }
        ++output;
        if (output != input) regions_[output] = current;
    }
    regions_.resize(output + 1);
}

bool XECVirtualJITRegistry::registerRegion(uintptr_t base,
                                           size_t length,
                                           XECGuestProtection guestProtection,
                                           XECVirtualJITMutation& mutation,
                                           std::string& diagnostic) {
    mutation = {};
    diagnostic.clear();
    uintptr_t end = 0;
    if (!checkedEnd(base, length, end)) {
        diagnostic = "invalid XEC virtual JIT region range";
        return false;
    }

    std::unique_lock lock(mutex_);
    if (limits_.maxRegions == 0 || regions_.size() >= limits_.maxRegions) {
        diagnostic = "XEC virtual JIT region capacity reached";
        return false;
    }
    if (length > limits_.maxTotalBytes || totalBytes_ > limits_.maxTotalBytes - length) {
        diagnostic = "XEC virtual JIT byte capacity reached";
        return false;
    }

    const auto position = std::lower_bound(
        regions_.begin(), regions_.end(), base,
        [](const XECVirtualJITRegion& region, uintptr_t address) {
            return region.base < address;
        });
    if (position != regions_.begin() && std::prev(position)->end() > base) {
        diagnostic = "XEC virtual JIT region overlaps an existing allocation";
        return false;
    }
    if (position != regions_.end() && position->base < end) {
        diagnostic = "XEC virtual JIT region overlaps an existing allocation";
        return false;
    }

    uint64_t generation = 0;
    if (!allocateGeneration(generation, diagnostic)) return false;
    try {
        regions_.insert(position, XECVirtualJITRegion{
            .base = base,
            .length = length,
            .guestProtection = guestProtection,
            .generation = generation,
        });
    } catch (const std::exception&) {
        diagnostic = "failed to allocate XEC virtual JIT region metadata";
        return false;
    }
    totalBytes_ += length;
    mutation = {
        .base = base,
        .length = length,
        .previousGeneration = 0,
        .generation = generation,
    };
    return true;
}

bool XECVirtualJITRegistry::protectRange(uintptr_t base,
                                         size_t length,
                                         XECGuestProtection guestProtection,
                                         XECVirtualJITMutation& mutation,
                                         std::string& diagnostic) {
    mutation = {};
    diagnostic.clear();
    uintptr_t end = 0;
    if (!checkedEnd(base, length, end)) {
        diagnostic = "invalid XEC virtual JIT protection range";
        return false;
    }

    std::unique_lock lock(mutex_);
    size_t first = 0;
    size_t last = 0;
    if (!rangeCovered(regions_, base, end, first, last)) {
        diagnostic = "XEC virtual JIT protection range is not fully registered";
        return false;
    }

    bool changesProtection = false;
    uint64_t previousGeneration = regions_[first].generation;
    bool heterogeneousGeneration = false;
    for (size_t index = first; index <= last; ++index) {
        const auto& region = regions_[index];
        if (region.guestProtection != guestProtection) changesProtection = true;
        if (region.generation != previousGeneration) heterogeneousGeneration = true;
    }
    if (!changesProtection) {
        mutation = {
            .base = base,
            .length = length,
            .previousGeneration = heterogeneousGeneration ? 0 : previousGeneration,
            .generation = heterogeneousGeneration ? 0 : previousGeneration,
        };
        return true;
    }

    uint64_t generation = 0;
    if (!allocateGeneration(generation, diagnostic)) return false;

    std::vector<XECVirtualJITRegion> candidate;
    try {
        candidate.reserve(regions_.size() + 2);
        for (size_t index = 0; index < first; ++index) candidate.push_back(regions_[index]);

        const auto& firstRegion = regions_[first];
        if (firstRegion.base < base) {
            candidate.push_back({
                .base = firstRegion.base,
                .length = static_cast<size_t>(base - firstRegion.base),
                .guestProtection = firstRegion.guestProtection,
                .generation = firstRegion.generation,
            });
        }

        candidate.push_back({
            .base = base,
            .length = length,
            .guestProtection = guestProtection,
            .generation = generation,
        });

        const auto& lastRegion = regions_[last];
        if (lastRegion.end() > end) {
            candidate.push_back({
                .base = end,
                .length = static_cast<size_t>(lastRegion.end() - end),
                .guestProtection = lastRegion.guestProtection,
                .generation = lastRegion.generation,
            });
        }
        for (size_t index = last + 1; index < regions_.size(); ++index)
            candidate.push_back(regions_[index]);
    } catch (const std::exception&) {
        diagnostic = "failed to split XEC virtual JIT protection metadata";
        return false;
    }

    if (candidate.size() > limits_.maxRegions) {
        diagnostic = "XEC virtual JIT protection split exceeds region capacity";
        return false;
    }
    regions_.swap(candidate);
    coalesceLocked();
    mutation = {
        .base = base,
        .length = length,
        .previousGeneration = heterogeneousGeneration ? 0 : previousGeneration,
        .generation = generation,
    };
    return true;
}

bool XECVirtualJITRegistry::markDirty(uintptr_t base,
                                      size_t length,
                                      XECVirtualJITMutation& mutation,
                                      std::string& diagnostic) {
    mutation = {};
    diagnostic.clear();
    uintptr_t end = 0;
    if (!checkedEnd(base, length, end)) {
        diagnostic = "invalid XEC virtual JIT dirty range";
        return false;
    }

    std::unique_lock lock(mutex_);
    size_t first = 0;
    size_t last = 0;
    if (!rangeCovered(regions_, base, end, first, last)) {
        diagnostic = "XEC virtual JIT dirty range is not fully registered";
        return false;
    }

    uint64_t generation = 0;
    if (!allocateGeneration(generation, diagnostic)) return false;
    const uint64_t previousGeneration = first == last ? regions_[first].generation : 0;

    std::vector<XECVirtualJITRegion> candidate;
    try {
        candidate.reserve(regions_.size() + 2);
        for (size_t index = 0; index < regions_.size(); ++index) {
            const auto& region = regions_[index];
            if (index < first || index > last) {
                candidate.push_back(region);
                continue;
            }

            const uintptr_t overlapBegin = std::max(base, region.base);
            const uintptr_t overlapEnd = std::min(end, region.end());
            if (region.base < overlapBegin) {
                candidate.push_back({
                    .base = region.base,
                    .length = static_cast<size_t>(overlapBegin - region.base),
                    .guestProtection = region.guestProtection,
                    .generation = region.generation,
                });
            }
            candidate.push_back({
                .base = overlapBegin,
                .length = static_cast<size_t>(overlapEnd - overlapBegin),
                .guestProtection = region.guestProtection,
                .generation = generation,
            });
            if (region.end() > overlapEnd) {
                candidate.push_back({
                    .base = overlapEnd,
                    .length = static_cast<size_t>(region.end() - overlapEnd),
                    .guestProtection = region.guestProtection,
                    .generation = region.generation,
                });
            }
        }
    } catch (const std::exception&) {
        diagnostic = "failed to split XEC virtual JIT dirty metadata";
        return false;
    }

    if (candidate.size() > limits_.maxRegions) {
        diagnostic = "XEC virtual JIT dirty split exceeds region capacity";
        return false;
    }
    regions_.swap(candidate);
    coalesceLocked();
    mutation = {
        .base = base,
        .length = length,
        .previousGeneration = previousGeneration,
        .generation = generation,
    };
    return true;
}

bool XECVirtualJITRegistry::unregisterRange(uintptr_t base,
                                            size_t length,
                                            std::string& diagnostic) {
    diagnostic.clear();
    uintptr_t end = 0;
    if (!checkedEnd(base, length, end)) {
        diagnostic = "invalid XEC virtual JIT release range";
        return false;
    }

    std::unique_lock lock(mutex_);
    size_t first = 0;
    size_t last = 0;
    if (!rangeCovered(regions_, base, end, first, last)) {
        diagnostic = "XEC virtual JIT release range is not fully registered";
        return false;
    }

    std::vector<XECVirtualJITRegion> candidate;
    try {
        candidate.reserve(regions_.size() + 1);
        for (size_t index = 0; index < regions_.size(); ++index) {
            const auto& region = regions_[index];
            if (index < first || index > last) {
                candidate.push_back(region);
                continue;
            }
            if (region.base < base) {
                candidate.push_back({
                    .base = region.base,
                    .length = static_cast<size_t>(base - region.base),
                    .guestProtection = region.guestProtection,
                    .generation = region.generation,
                });
            }
            if (region.end() > end) {
                candidate.push_back({
                    .base = end,
                    .length = static_cast<size_t>(region.end() - end),
                    .guestProtection = region.guestProtection,
                    .generation = region.generation,
                });
            }
        }
    } catch (const std::exception&) {
        diagnostic = "failed to split XEC virtual JIT release metadata";
        return false;
    }

    regions_.swap(candidate);
    totalBytes_ -= length;
    coalesceLocked();
    return true;
}

std::optional<XECVirtualJITRegion> XECVirtualJITRegistry::lookup(uintptr_t address) const {
    std::shared_lock lock(mutex_);
    const auto found = std::upper_bound(
        regions_.begin(), regions_.end(), address,
        [](uintptr_t value, const XECVirtualJITRegion& region) {
            return value < region.base;
        });
    if (found == regions_.begin()) return std::nullopt;
    const auto& region = *std::prev(found);
    if (address < region.base || address >= region.end()) return std::nullopt;
    return region;
}

std::vector<XECVirtualJITRegion> XECVirtualJITRegistry::snapshot() const {
    std::shared_lock lock(mutex_);
    return regions_;
}

size_t XECVirtualJITRegistry::totalBytes() const {
    std::shared_lock lock(mutex_);
    return totalBytes_;
}

size_t XECVirtualJITRegistry::regionCount() const {
    std::shared_lock lock(mutex_);
    return regions_.size();
}

}  // namespace mosaic::exec
