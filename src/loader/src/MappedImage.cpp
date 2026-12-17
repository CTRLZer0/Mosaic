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
#include <limits>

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

}  // namespace mosaic::loader
