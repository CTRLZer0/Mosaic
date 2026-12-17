/*
 * Mosaic — mapped Mach-O address translation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free VM/runtime/file address translation for mapped images.
 * Changelog:
 * - 2026-08-28: expose mapped offsets for file-backed __LINKEDIT payloads.
 * - 2026-08-28: cache the last VM/file segment per thread for fixup hot paths.
 * - 2026-12-17: translate through compact segment storage for sparse images.
 */
#include <mosaic/loader/MappedImage.h>

#include <algorithm>
#include <cstring>
#include <limits>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

namespace {

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

template <typename Segment>
bool vmRangeFits(const Segment& segment, uint64_t address,
                 uint64_t size) {
    if (segment.virtualSize == 0 || address < segment.virtualAddress) {
        return false;
    }
    return rangeFits(address - segment.virtualAddress, size, segment.virtualSize);
}

template <typename Segment>
bool fileRangeFits(const Segment& segment, uint64_t fileOffset,
                   uint64_t size) {
    return segment.fileSize > 0 && fileOffset >= segment.fileOffset &&
           rangeFits(fileOffset - segment.fileOffset, size, segment.fileSize);
}

struct SegmentLookupCache {
    const MappedImage* image = nullptr;
    size_t vmIndex = std::numeric_limits<size_t>::max();
    size_t fileIndex = std::numeric_limits<size_t>::max();
};

// Fixups and ObjC metadata walks usually touch many addresses inside the same
// __DATA/__DATA_CONST or __LINKEDIT segment. Keep the previous segment per
// thread so the common case is a few integer comparisons with no locks.
thread_local SegmentLookupCache gSegmentLookupCache;

}  // namespace

std::optional<size_t> MappedImage::offsetForVMAddress(uint64_t preferredAddress,
                                                      uint64_t size) const {
    if (preferredAddress < preferredBaseAddress_) {
        return std::nullopt;
    }

    const MaterializedSegment* segment = nullptr;
    if (gSegmentLookupCache.image == this &&
        gSegmentLookupCache.vmIndex < materializedSegments_.size()) {
        const auto& cached = materializedSegments_[gSegmentLookupCache.vmIndex];
        if (vmRangeFits(cached, preferredAddress, size)) {
            segment = &cached;
        }
    }

    if (segment == nullptr) {
        const auto found = std::find_if(
            materializedSegments_.begin(), materializedSegments_.end(),
            [preferredAddress, size](const MaterializedSegment& candidate) {
                return vmRangeFits(candidate, preferredAddress, size);
            });
        if (found == materializedSegments_.end()) {
            return std::nullopt;
        }
        const size_t index =
            static_cast<size_t>(found - materializedSegments_.begin());
        gSegmentLookupCache.image = this;
        gSegmentLookupCache.vmIndex = index;
        segment = &*found;
    }

    const uint64_t segmentDelta = preferredAddress - segment->virtualAddress;
    if (segmentDelta > std::numeric_limits<size_t>::max() ||
        segment->storageOffset > bytes_.size() ||
        !rangeFits(static_cast<uint64_t>(segment->storageOffset), segmentDelta,
                   bytes_.size())) {
        return std::nullopt;
    }
    const uint64_t offset = static_cast<uint64_t>(segment->storageOffset) + segmentDelta;
    if (!rangeFits(offset, size, bytes_.size())) {
        return std::nullopt;
    }
    return static_cast<size_t>(offset);
}

std::optional<uint64_t> MappedImage::runtimeAddressForVMAddress(
    uint64_t preferredAddress) const {
    if (!offsetForVMAddress(preferredAddress).has_value() ||
        preferredAddress < preferredBaseAddress_) {
        return std::nullopt;
    }
    const uint64_t delta = preferredAddress - preferredBaseAddress_;
    if (loadAddress_ > std::numeric_limits<uint64_t>::max() - delta) {
        return std::nullopt;
    }
    return loadAddress_ + delta;
}

std::optional<size_t> MappedImage::offsetForRuntimeAddress(uint64_t runtimeAddress,
                                                           uint64_t size) const {
    if (runtimeAddress < loadAddress_) {
        return std::nullopt;
    }
    const uint64_t runtimeOffset = runtimeAddress - loadAddress_;
    if (runtimeOffset > std::numeric_limits<uint64_t>::max() - preferredBaseAddress_) {
        return std::nullopt;
    }
    return offsetForVMAddress(preferredBaseAddress_ + runtimeOffset, size);
}

std::optional<size_t> MappedImage::offsetForFileOffset(uint64_t fileOffset,
                                                       uint64_t size) const {
    const MaterializedSegment* segment = nullptr;
    if (gSegmentLookupCache.image == this &&
        gSegmentLookupCache.fileIndex < materializedSegments_.size()) {
        const auto& cached = materializedSegments_[gSegmentLookupCache.fileIndex];
        if (fileRangeFits(cached, fileOffset, size)) {
            segment = &cached;
        }
    }

    if (segment == nullptr) {
        const auto found = std::find_if(
            materializedSegments_.begin(), materializedSegments_.end(),
            [fileOffset, size](const MaterializedSegment& candidate) {
                return fileRangeFits(candidate, fileOffset, size);
            });
        if (found == materializedSegments_.end()) {
            return std::nullopt;
        }
        const size_t index =
            static_cast<size_t>(found - materializedSegments_.begin());
        gSegmentLookupCache.image = this;
        gSegmentLookupCache.fileIndex = index;
        segment = &*found;
    }

    const uint64_t fileDelta = fileOffset - segment->fileOffset;
    if (fileDelta > std::numeric_limits<uint64_t>::max() - segment->virtualAddress) {
        return std::nullopt;
    }
    const uint64_t preferredAddress = segment->virtualAddress + fileDelta;
    return offsetForVMAddress(preferredAddress, size);
}

std::optional<uint64_t> MappedImage::runtimeAddressForFileOffset(uint64_t fileOffset) const {
    constexpr uint64_t kAddressSize = 1;
    if (!offsetForFileOffset(fileOffset, kAddressSize).has_value()) {
        return std::nullopt;
    }
    const MaterializedSegment* segment = nullptr;
    if (gSegmentLookupCache.image == this &&
        gSegmentLookupCache.fileIndex < materializedSegments_.size()) {
        const auto& cached = materializedSegments_[gSegmentLookupCache.fileIndex];
        if (fileRangeFits(cached, fileOffset, kAddressSize)) {
            segment = &cached;
        }
    }
    if (segment == nullptr) {
        const auto found = std::find_if(
            materializedSegments_.begin(), materializedSegments_.end(),
            [fileOffset](const MaterializedSegment& candidate) {
                return fileRangeFits(candidate, fileOffset, kAddressSize);
            });
        if (found == materializedSegments_.end()) {
            return std::nullopt;
        }
        segment = &*found;
    }
    const uint64_t fileDelta = fileOffset - segment->fileOffset;
    if (fileDelta > std::numeric_limits<uint64_t>::max() - segment->virtualAddress) {
        return std::nullopt;
    }
    return runtimeAddressForVMAddress(segment->virtualAddress + fileDelta);
}

std::vector<MappedImage::MaterializedSegmentRange>
MappedImage::materializedSegmentRanges() const {
    std::vector<MaterializedSegmentRange> ranges;
    ranges.reserve(materializedSegments_.size());
    for (const auto& segment : materializedSegments_) {
        ranges.push_back(MaterializedSegmentRange{
            segment.virtualAddress, segment.virtualSize, segment.storageOffset});
    }
    return ranges;
}

core::Status MappedImage::appendSyntheticSegment(std::string_view name,
                                                 std::span<const uint8_t> data,
                                                 uint64_t& virtualAddress) {
    constexpr uint64_t kSegmentPage = 0x4000ULL;
    if (data.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "synthetic Mach-O segment has no data");
    }
    if (name.empty() || name.size() >= 16) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "synthetic Mach-O segment name is invalid");
    }
    if (data.size() > std::numeric_limits<uint64_t>::max() - (kSegmentPage - 1)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "synthetic Mach-O segment size overflows");
    }
    const uint64_t paddedSize =
        (static_cast<uint64_t>(data.size()) + (kSegmentPage - 1)) & ~(kSegmentPage - 1);
    const uint64_t spanEnd = preferredBaseAddress_ + virtualSpanSize_;
    if (spanEnd < preferredBaseAddress_) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "synthetic Mach-O segment base overflows");
    }

    uint64_t targetVA = 0;
    bool placedInGap = false;
    for (size_t index = 0; index < materializedSegments_.size(); ++index) {
        const auto& current = materializedSegments_[index];
        if (current.virtualAddress > std::numeric_limits<uint64_t>::max() -
                                        current.virtualSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Mach-O segment range overflows");
        }
        const uint64_t currentEnd = current.virtualAddress + current.virtualSize;
        if (index + 1 < materializedSegments_.size()) {
            const auto& next = materializedSegments_[index + 1];
            if (next.virtualAddress <= currentEnd) continue;
            const uint64_t candidateStart =
                (currentEnd + (kSegmentPage - 1)) & ~(kSegmentPage - 1);
            const uint64_t nextPageStart = next.virtualAddress & ~(kSegmentPage - 1);
            if (candidateStart <= nextPageStart &&
                paddedSize <= nextPageStart - candidateStart) {
                targetVA = candidateStart;
                placedInGap = true;
                break;
            }
        }
    }
    if (!placedInGap) {
        targetVA = (spanEnd + (kSegmentPage - 1)) & ~(kSegmentPage - 1);
    }
    if (targetVA > std::numeric_limits<uint64_t>::max() - paddedSize ||
        targetVA < preferredBaseAddress_) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "synthetic Mach-O segment virtual range overflows");
    }
    const uint64_t newEnd = targetVA + paddedSize;
    if (newEnd < preferredBaseAddress_) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "synthetic Mach-O segment virtual range overflows");
    }
    const uint64_t newSpan = newEnd - preferredBaseAddress_;
    const uint64_t oldSpan = virtualSpanSize_;
    const bool contiguous =
        contiguous_ && !placedInGap && targetVA == spanEnd &&
        bytes_.size() == oldSpan;

    const size_t storageOffset = bytes_.size();
    if (bytes_.size() > std::numeric_limits<size_t>::max() -
                              static_cast<size_t>(paddedSize)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "synthetic Mach-O segment exceeds host storage");
    }
    bytes_.resize(bytes_.size() + static_cast<size_t>(paddedSize), 0);
    std::copy(data.begin(), data.end(),
              bytes_.begin() + static_cast<std::ptrdiff_t>(storageOffset));

    MaterializedSegment materialized;
    materialized.virtualAddress = targetVA;
    materialized.virtualSize = paddedSize;
    materialized.fileOffset = 0;
    materialized.fileSize = 0;
    materialized.storageOffset = storageOffset;
    const auto position = std::lower_bound(
        materializedSegments_.begin(), materializedSegments_.end(), targetVA,
        [](const MaterializedSegment& segment, uint64_t address) {
            return segment.virtualAddress < address;
        });
    materializedSegments_.insert(position, materialized);

    SegmentInfo segment;
    segment.name.assign(name);
    segment.virtualAddress = targetVA;
    segment.virtualSize = paddedSize;
    segment.fileOffset = 0;
    segment.fileSize = 0;
    segment.maximumProtection = 1;
    segment.initialProtection = 1;
    // Keep load-command order for image metadata consumers; materialized
    // segments remain sorted by virtual address for translation lookups.
    info_.segments.push_back(std::move(segment));

    virtualSpanSize_ = std::max(virtualSpanSize_, newSpan);
    contiguous_ = contiguous;
    virtualAddress = targetVA;
    return core::Status::ok();
}

}  // namespace mosaic::loader
