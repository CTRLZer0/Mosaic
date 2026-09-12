/*
 * Mosaic — Legacy32 signed AOT carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Carrier.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kMachMagic64 = 0xfeedfacfU;
constexpr uint32_t kCpuTypeArm64 = 0x0100000cU;
constexpr uint32_t kCpuSubtypeArm64All = 0U;
constexpr uint32_t kMachDylib = 0x6U;
constexpr uint32_t kMachNoUndefs = 0x1U;
constexpr uint32_t kMachDyldLink = 0x4U;
constexpr uint32_t kMachTwoLevel = 0x80U;

constexpr uint32_t kSegment64 = 0x19U;
constexpr uint32_t kIdDylib = 0x0dU;
constexpr uint32_t kCodeSignature = 0x1dU;
constexpr uint32_t kDyldInfoOnly = 0x80000022U;
constexpr uint32_t kBuildVersion = 0x32U;
constexpr uint32_t kPlatformIOS = 2U;

constexpr uint32_t kVmProtRead = 0x1U;
constexpr uint32_t kVmProtExecute = 0x4U;
constexpr uint32_t kSectionRegular = 0x0U;
constexpr uint32_t kSectionPureInstructions = 0x80000000U;
constexpr uint32_t kSectionSomeInstructions = 0x00000400U;

constexpr size_t kMachHeader64Size = 32U;
constexpr size_t kSegment64Size = 72U;
constexpr size_t kSection64Size = 80U;
constexpr size_t kDylibCommandBaseSize = 24U;
constexpr size_t kBuildVersionSize = 24U;
constexpr size_t kDyldInfoSize = 48U;
constexpr size_t kCodeSignatureSize = 16U;
constexpr std::string_view kInstallName = "@rpath/MosaicLegacy32AOT.dylib";

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool alignUp(uint64_t value, uint32_t alignment, uint64_t& out) {
    const uint64_t mask = static_cast<uint64_t>(alignment - 1U);
    if (value > std::numeric_limits<uint64_t>::max() - mask) return false;
    out = (value + mask) & ~mask;
    return true;
}

void put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

void put64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    put32(bytes, offset, static_cast<uint32_t>(value));
    put32(bytes, offset + 4U, static_cast<uint32_t>(value >> 32U));
}

void putFixed(std::vector<uint8_t>& bytes, size_t offset, size_t capacity,
              std::string_view value) {
    const size_t count = std::min(capacity, value.size());
    if (count != 0U) std::memcpy(bytes.data() + offset, value.data(), count);
}

uint32_t packedVersion(uint32_t major, uint32_t minor, uint32_t patch = 0U) {
    return (major << 16U) | (minor << 8U) | patch;
}

size_t alignedCommandSize(size_t size) {
    return (size + 7U) & ~size_t{7U};
}

}  // namespace

core::Status AOT32Carrier::build(std::span<const uint8_t> translatedCode,
                                 std::vector<uint8_t>& machO,
                                 AOT32CarrierLayout* layout) {
    machO.clear();
    if (layout != nullptr) *layout = {};
    if (translatedCode.empty()) return invalid("AOT32 carrier code payload is empty");
    if ((translatedCode.size() & 3U) != 0U ||
        translatedCode.size() > std::numeric_limits<uint32_t>::max()) {
        return invalid("AOT32 carrier code payload is not a valid AArch64 byte stream");
    }

    const size_t dylibCommandSize = alignedCommandSize(
        kDylibCommandBaseSize + kInstallName.size() + 1U);
    const size_t textCommandSize = kSegment64Size + kSection64Size;
    const size_t commandBytes = textCommandSize + kSegment64Size +
        dylibCommandSize + kBuildVersionSize + kDyldInfoSize + kCodeSignatureSize;
    constexpr uint32_t commandCount = 6U;
    if (commandBytes > std::numeric_limits<uint32_t>::max() ||
        kMachHeader64Size + commandBytes > kCodeAlignment) {
        return invalid("AOT32 carrier load commands exceed reserved header page");
    }

    const uint64_t rawCodeEnd = static_cast<uint64_t>(kCodeAlignment) + translatedCode.size();
    uint64_t linkeditOffset64 = 0U;
    if (!alignUp(rawCodeEnd, kCodeAlignment, linkeditOffset64) ||
        linkeditOffset64 > std::numeric_limits<uint32_t>::max()) {
        return invalid("AOT32 carrier size exceeds Mach-O 32-bit file-offset contract");
    }
    const uint32_t linkeditOffset = static_cast<uint32_t>(linkeditOffset64);
    machO.assign(linkeditOffset, 0U);

    // mach_header_64
    put32(machO, 0U, kMachMagic64);
    put32(machO, 4U, kCpuTypeArm64);
    put32(machO, 8U, kCpuSubtypeArm64All);
    put32(machO, 12U, kMachDylib);
    put32(machO, 16U, commandCount);
    put32(machO, 20U, static_cast<uint32_t>(commandBytes));
    put32(machO, 24U, kMachNoUndefs | kMachDyldLink | kMachTwoLevel);
    put32(machO, 28U, 0U);

    size_t cursor = kMachHeader64Size;

    // __TEXT + __mo32. VM addresses are file-relative; dyld supplies the slide.
    put32(machO, cursor + 0U, kSegment64);
    put32(machO, cursor + 4U, static_cast<uint32_t>(textCommandSize));
    putFixed(machO, cursor + 8U, 16U, "__TEXT");
    put64(machO, cursor + 24U, 0U);
    put64(machO, cursor + 32U, linkeditOffset);
    put64(machO, cursor + 40U, 0U);
    put64(machO, cursor + 48U, linkeditOffset);
    put32(machO, cursor + 56U, kVmProtRead | kVmProtExecute);
    put32(machO, cursor + 60U, kVmProtRead | kVmProtExecute);
    put32(machO, cursor + 64U, 1U);
    put32(machO, cursor + 68U, 0U);

    const size_t section = cursor + kSegment64Size;
    putFixed(machO, section + 0U, 16U, "__mo32");
    putFixed(machO, section + 16U, 16U, "__TEXT");
    put64(machO, section + 32U, kCodeAlignment);
    put64(machO, section + 40U, translatedCode.size());
    put32(machO, section + 48U, kCodeAlignment);
    put32(machO, section + 52U, 2U); // 2^2 = 4-byte AArch64 alignment.
    put32(machO, section + 56U, 0U);
    put32(machO, section + 60U, 0U);
    put32(machO, section + 64U,
          kSectionRegular | kSectionPureInstructions | kSectionSomeInstructions);
    put32(machO, section + 68U, 0U);
    put32(machO, section + 72U, 0U);
    put32(machO, section + 76U, 0U);
    cursor += textCommandSize;

    // __LINKEDIT starts empty. MOSAICPrepareCodeSignature grows it after the
    // LC_CODE_SIGNATURE dataoff/datasize are finalized.
    put32(machO, cursor + 0U, kSegment64);
    put32(machO, cursor + 4U, static_cast<uint32_t>(kSegment64Size));
    putFixed(machO, cursor + 8U, 16U, "__LINKEDIT");
    put64(machO, cursor + 24U, linkeditOffset);
    put64(machO, cursor + 32U, 0U);
    put64(machO, cursor + 40U, linkeditOffset);
    put64(machO, cursor + 48U, 0U);
    put32(machO, cursor + 56U, kVmProtRead);
    put32(machO, cursor + 60U, kVmProtRead);
    put32(machO, cursor + 64U, 0U);
    put32(machO, cursor + 68U, 0U);
    cursor += kSegment64Size;

    put32(machO, cursor + 0U, kIdDylib);
    put32(machO, cursor + 4U, static_cast<uint32_t>(dylibCommandSize));
    put32(machO, cursor + 8U, static_cast<uint32_t>(kDylibCommandBaseSize));
    put32(machO, cursor + 12U, 0U);
    put32(machO, cursor + 16U, packedVersion(1U, 0U));
    put32(machO, cursor + 20U, packedVersion(1U, 0U));
    putFixed(machO, cursor + kDylibCommandBaseSize,
             dylibCommandSize - kDylibCommandBaseSize, kInstallName);
    cursor += dylibCommandSize;

    put32(machO, cursor + 0U, kBuildVersion);
    put32(machO, cursor + 4U, static_cast<uint32_t>(kBuildVersionSize));
    put32(machO, cursor + 8U, kPlatformIOS);
    put32(machO, cursor + 12U, packedVersion(17U, 4U));
    put32(machO, cursor + 16U, packedVersion(17U, 4U));
    put32(machO, cursor + 20U, 0U);
    cursor += kBuildVersionSize;

    put32(machO, cursor + 0U, kDyldInfoOnly);
    put32(machO, cursor + 4U, static_cast<uint32_t>(kDyldInfoSize));
    // All ten offset/size fields remain zero: the carrier has no imports,
    // exports, rebases or lazy bindings.
    cursor += kDyldInfoSize;

    put32(machO, cursor + 0U, kCodeSignature);
    put32(machO, cursor + 4U, static_cast<uint32_t>(kCodeSignatureSize));
    put32(machO, cursor + 8U, 0U);
    put32(machO, cursor + 12U, 0U);
    cursor += kCodeSignatureSize;

    if (cursor != kMachHeader64Size + commandBytes) {
        machO.clear();
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "AOT32 carrier command layout is inconsistent");
    }

    std::copy(translatedCode.begin(), translatedCode.end(),
              machO.begin() + kCodeAlignment);

    if (layout != nullptr) {
        layout->codeFileOffset = kCodeAlignment;
        layout->codeSize = static_cast<uint32_t>(translatedCode.size());
        layout->linkeditFileOffset = linkeditOffset;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
