/*
 * Mosaic — mapped Mach-O address translation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free VM/runtime/file address translation for mapped images.
 * Changelog:
 * - 2026-08-28: expose mapped offsets for file-backed __LINKEDIT payloads.
 * - 2026-08-28: cache the last VM/file segment per thread for fixup hot paths.
 */
#include <mosaic/loader/MappedImage.h>

#include <algorithm>
#include <limits>

namespace mosaic::loader {

namespace {

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

bool vmRangeFits(const SegmentInfo& segment, uint64_t address, uint64_t size) {
    if (segment.name == "__PAGEZERO" || segment.virtualSize == 0 ||
        address < segment.virtualAddress) {
        return false;
    }
    return rangeFits(address - segment.virtualAddress, size, segment.virtualSize);
}

bool fileRangeFits(const SegmentInfo& segment, uint64_t fileOffset, uint64_t size) {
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

    const SegmentInfo* segment = nullptr;
    if (gSegmentLookupCache.image == this &&
        gSegmentLookupCache.vmIndex < info_.segments.size()) {
        const auto& cached = info_.segments[gSegmentLookupCache.vmIndex];
        if (vmRangeFits(cached, preferredAddress, size)) {
            segment = &cached;
        }
    }

    if (segment == nullptr) {
        const auto found = std::find_if(
            info_.segments.begin(), info_.segments.end(),
            [preferredAddress, size](const SegmentInfo& candidate) {
                return vmRangeFits(candidate, preferredAddress, size);
            });
        if (found == info_.segments.end()) {
            return std::nullopt;
        }
        const size_t index = static_cast<size_t>(found - info_.segments.begin());
        gSegmentLookupCache.image = this;
        gSegmentLookupCache.vmIndex = index;
        segment = &*found;
    }

    (void)segment;
    const uint64_t offset = preferredAddress - preferredBaseAddress_;
    if (!rangeFits(offset, size, bytes_.size())) {
        return std::nullopt;
    }
    return static_cast<size_t>(offset);
}

std::optional<uint64_t> MappedImage::runtimeAddressForVMAddress(
    uint64_t preferredAddress) const {
    if (!offsetForVMAddress(preferredAddress).has_value()) {
        return std::nullopt;
    }
    return loadAddress_ + (preferredAddress - preferredBaseAddress_);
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
    const SegmentInfo* segment = nullptr;
    if (gSegmentLookupCache.image == this &&
        gSegmentLookupCache.fileIndex < info_.segments.size()) {
        const auto& cached = info_.segments[gSegmentLookupCache.fileIndex];
        if (fileRangeFits(cached, fileOffset, size)) {
            segment = &cached;
        }
    }

    if (segment == nullptr) {
        const auto found = std::find_if(
            info_.segments.begin(), info_.segments.end(),
            [fileOffset, size](const SegmentInfo& candidate) {
                return fileRangeFits(candidate, fileOffset, size);
            });
        if (found == info_.segments.end()) {
            return std::nullopt;
        }
        const size_t index = static_cast<size_t>(found - info_.segments.begin());
        gSegmentLookupCache.image = this;
        gSegmentLookupCache.fileIndex = index;
        segment = &*found;
    }

    const uint64_t preferredAddress =
        segment->virtualAddress + (fileOffset - segment->fileOffset);
    return offsetForVMAddress(preferredAddress, size);
}

std::optional<uint64_t> MappedImage::runtimeAddressForFileOffset(uint64_t fileOffset) const {
    const auto offset = offsetForFileOffset(fileOffset);
    if (!offset.has_value()) {
        return std::nullopt;
    }
    if (*offset > std::numeric_limits<uint64_t>::max() - loadAddress_) {
        return std::nullopt;
    }
    return loadAddress_ + static_cast<uint64_t>(*offset);
}

}  // namespace mosaic::loader
