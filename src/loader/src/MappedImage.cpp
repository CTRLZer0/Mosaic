/*
 * Mosaic — mapped Mach-O address translation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free VM/runtime/file address translation for mapped images.
 * Changelog:
 * - 2026-09-01: reuse core checked arithmetic and close address-addition overflow gaps.
 * - 2026-08-28: expose mapped offsets for file-backed __LINKEDIT payloads.
 * - 2026-08-28: cache the last VM/file segment per thread for fixup hot paths.
 */
#include <mosaic/loader/MappedImage.h>

#include <mosaic/core/CheckedArithmetic.h>

#include <algorithm>
#include <limits>

namespace mosaic::loader {

namespace {

bool vmRangeFits(const SegmentInfo& segment, uint64_t address, uint64_t size) {
    if (segment.name == "__PAGEZERO" || segment.virtualSize == 0 ||
        address < segment.virtualAddress) {
        return false;
    }
    return core::rangeFits(address - segment.virtualAddress, size, segment.virtualSize);
}

bool fileRangeFits(const SegmentInfo& segment, uint64_t fileOffset, uint64_t size) {
    return segment.fileSize > 0 && fileOffset >= segment.fileOffset &&
           core::rangeFits(fileOffset - segment.fileOffset, size, segment.fileSize);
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
    if (!core::rangeFits(offset, size, bytes_.size())) {
        return std::nullopt;
    }
    return static_cast<size_t>(offset);
}

std::optional<uint64_t> MappedImage::runtimeAddressForVMAddress(
    uint64_t preferredAddress) const {
    if (!offsetForVMAddress(preferredAddress).has_value()) {
        return std::nullopt;
    }
    uint64_t runtimeAddress = 0;
    if (!core::checkedAdd(loadAddress_, preferredAddress - preferredBaseAddress_,
                          runtimeAddress)) {
        return std::nullopt;
    }
    return runtimeAddress;
}

std::optional<size_t> MappedImage::offsetForRuntimeAddress(uint64_t runtimeAddress,
                                                           uint64_t size) const {
    if (runtimeAddress < loadAddress_) {
        return std::nullopt;
    }
    const uint64_t runtimeOffset = runtimeAddress - loadAddress_;
    uint64_t preferredAddress = 0;
    if (!core::checkedAdd(preferredBaseAddress_, runtimeOffset, preferredAddress)) {
        return std::nullopt;
    }
    return offsetForVMAddress(preferredAddress, size);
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

    uint64_t preferredAddress = 0;
    if (!core::checkedAdd(segment->virtualAddress,
                          fileOffset - segment->fileOffset,
                          preferredAddress)) {
        return std::nullopt;
    }
    return offsetForVMAddress(preferredAddress, size);
}

std::optional<uint64_t> MappedImage::runtimeAddressForFileOffset(uint64_t fileOffset) const {
    const auto offset = offsetForFileOffset(fileOffset);
    if (!offset.has_value()) {
        return std::nullopt;
    }
    uint64_t runtimeAddress = 0;
    if (!core::checkedAdd(loadAddress_, static_cast<uint64_t>(*offset), runtimeAddress)) {
        return std::nullopt;
    }
    return runtimeAddress;
}

}  // namespace mosaic::loader
