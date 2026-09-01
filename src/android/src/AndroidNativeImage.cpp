/*
 * Mosaic — experimental Android native image layout.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Host-page-aware PT_LOAD planning for native Android AArch64 images.
 *         No virtual memory is allocated here.
 * Changelog:
 * - 2026-09-01: initial 4 KiB/16 KiB compatibility and W^X classification.
 */
#include <mosaic/android/AndroidNativeImage.h>

#include <algorithm>
#include <limits>

namespace mosaic::android {
namespace {

constexpr uint32_t kProgramFlagExecute = 0x1;
constexpr uint32_t kProgramFlagWrite = 0x2;
constexpr uint32_t kProgramFlagRead = 0x4;
constexpr uint64_t kMinimumHostPageSize = 4096;
constexpr uint64_t kMaximumHostPageSize = 64 * 1024;

bool isPowerOfTwo(uint64_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

uint64_t alignDown(uint64_t value, uint64_t alignment) {
    return value & ~(alignment - 1);
}

bool alignUp(uint64_t value, uint64_t alignment, uint64_t& out) {
    if (value > std::numeric_limits<uint64_t>::max() - (alignment - 1)) return false;
    out = (value + alignment - 1) & ~(alignment - 1);
    return true;
}

bool rangesOverlap(uint64_t lhsStart, uint64_t lhsEnd,
                   uint64_t rhsStart, uint64_t rhsEnd) {
    return lhsStart < rhsEnd && rhsStart < lhsEnd;
}

}  // namespace

core::Status buildAndroidNativeImageLayout(const AndroidElfInfo& elf,
                                           uint64_t hostPageSize,
                                           AndroidNativeImageLayout& out) {
    out = {};
    if (!isPowerOfTwo(hostPageSize) || hostPageSize < kMinimumHostPageSize ||
        hostPageSize > kMaximumHostPageSize) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android native host page size is invalid");
    }
    if (elf.loadSegments.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native image contains no load segments");
    }

    out.hostPageSize = hostPageSize;
    out.imageStart = std::numeric_limits<uint64_t>::max();
    out.imageEnd = 0;
    out.segments.reserve(elf.loadSegments.size());

    for (const AndroidElfLoadSegment& segment : elf.loadSegments) {
        if (segment.memorySize == 0 || segment.fileSize > segment.memorySize ||
            addWouldOverflow(segment.virtualAddress, segment.memorySize)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native load segment has invalid memory bounds");
        }
        if (segment.alignment > 1 && !isPowerOfTwo(segment.alignment)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native load segment alignment is invalid");
        }

        const bool readable = (segment.flags & kProgramFlagRead) != 0;
        const bool writable = (segment.flags & kProgramFlagWrite) != 0;
        const bool executable = (segment.flags & kProgramFlagExecute) != 0;
        if (writable && executable) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android native image contains a writable+executable PT_LOAD segment");
        }

        const uint64_t memoryEnd = segment.virtualAddress + segment.memorySize;
        const uint64_t pageStart = alignDown(segment.virtualAddress, hostPageSize);
        uint64_t pageEnd = 0;
        if (!alignUp(memoryEnd, hostPageSize, pageEnd) || pageEnd <= pageStart) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native load segment page range overflows");
        }

        const bool hostPageCongruent =
            (segment.virtualAddress & (hostPageSize - 1)) ==
            (segment.fileOffset & (hostPageSize - 1));
        if (!hostPageCongruent) out.requiresCopyMapping = true;

        out.imageStart = std::min(out.imageStart, pageStart);
        out.imageEnd = std::max(out.imageEnd, pageEnd);
        out.maximumSegmentAlignment = std::max(
            out.maximumSegmentAlignment, std::max<uint64_t>(segment.alignment, 1));
        out.segments.push_back(AndroidNativeSegmentLayout{
            segment.fileOffset,
            segment.fileSize,
            segment.virtualAddress,
            segment.memorySize,
            pageStart,
            pageEnd,
            readable,
            writable,
            executable,
            hostPageCongruent,
        });
    }

    if (out.imageEnd <= out.imageStart) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native image has an empty virtual range");
    }
    out.imageSize = out.imageEnd - out.imageStart;

    // Android ELF boundaries may be legal on a 4 KiB kernel but collapse onto a
    // single 16 KiB Apple host page. If one sub-range needs write access and a
    // different sub-range needs execute access, unioning host permissions would
    // create W+X. Classify that image for DBT/emulated-page handling instead.
    for (size_t lhsIndex = 0; lhsIndex < out.segments.size(); ++lhsIndex) {
        const auto& lhs = out.segments[lhsIndex];
        for (size_t rhsIndex = lhsIndex + 1; rhsIndex < out.segments.size(); ++rhsIndex) {
            const auto& rhs = out.segments[rhsIndex];
            if (!rangesOverlap(lhs.pageStart, lhs.pageEnd, rhs.pageStart, rhs.pageEnd)) continue;
            if ((lhs.writable && rhs.executable) || (lhs.executable && rhs.writable)) {
                out.requiresPagePermissionEmulation = true;
            }
        }
    }

    return core::Status::ok();
}

}  // namespace mosaic::android
