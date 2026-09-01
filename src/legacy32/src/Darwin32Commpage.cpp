/*
 * Mosaic — legacy iOS ARM32 Darwin commpage personality.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Darwin32Commpage.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kVersionOffset = 0x01EU;
constexpr size_t kCpuCapabilitiesOffset = 0x020U;
constexpr size_t kConfiguredCpuOffset = 0x022U;
constexpr size_t kUserPageShiftOffset = 0x024U;
constexpr size_t kCacheLineSizeOffset = 0x026U;
constexpr size_t kActiveCpuOffset = 0x034U;
constexpr size_t kPhysicalCpuOffset = 0x035U;
constexpr size_t kLogicalCpuOffset = 0x036U;
constexpr size_t kKernelPageShiftOffset = 0x037U;
constexpr size_t kMemorySizeOffset = 0x038U;
constexpr size_t kCpuFamilyOffset = 0x080U;
constexpr size_t kDeveloperFirmwareOffset = 0x084U;
constexpr uint32_t kCapabilityUniprocessor = 0x00008000U;
constexpr uint32_t kCapabilityCpuCountMask = 0x00FF0000U;

void put16(std::array<uint8_t, Darwin32Commpage::kSize>& page,
           size_t offset, uint16_t value) {
    page[offset] = static_cast<uint8_t>(value);
    page[offset + 1U] = static_cast<uint8_t>(value >> 8U);
}

void put32(std::array<uint8_t, Darwin32Commpage::kSize>& page,
           size_t offset, uint32_t value) {
    for (unsigned byte = 0; byte < 4U; ++byte) {
        page[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

void put64(std::array<uint8_t, Darwin32Commpage::kSize>& page,
           size_t offset, uint64_t value) {
    for (unsigned byte = 0; byte < 8U; ++byte) {
        page[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

core::Status validate(const Darwin32CommpageConfig& config) {
    if (config.configuredCPUs == 0 || config.activeCPUs == 0 ||
        config.physicalCPUs == 0 || config.logicalCPUs == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Darwin32 commpage CPU counts must be non-zero");
    }
    if (config.activeCPUs > config.configuredCPUs ||
        config.physicalCPUs > config.configuredCPUs ||
        config.logicalCPUs > config.configuredCPUs) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Darwin32 commpage CPU counts are inconsistent");
    }
    if (config.userPageShift < 12U || config.userPageShift > 16U ||
        config.kernelPageShift < 12U || config.kernelPageShift > 16U) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Darwin32 commpage page shift is outside supported range");
    }
    if (config.cacheLineSize == 0 ||
        (config.cacheLineSize & (config.cacheLineSize - 1U)) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Darwin32 commpage cache-line size must be a power of two");
    }
    if (config.memorySize == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Darwin32 commpage memory size must be non-zero");
    }
    return core::Status::ok();
}

}  // namespace

core::Status Darwin32Commpage::install(GuestAddressSpace& memory,
                                        const Darwin32CommpageConfig& config) {
    auto status = validate(config);
    if (!status) return status;

    std::array<uint8_t, kSize> page{};
    put16(page, kVersionOffset, kLayoutVersion);

    // _COMM_PAGE_CPU_CAPABILITIES and _COMM_PAGE_NCPUS intentionally overlap in
    // XNU's historical layout. Normalize both the count byte and kUP so the
    // personality cannot expose internally contradictory CPU topology.
    uint32_t capabilities = config.cpuCapabilities &
                            ~(kCapabilityCpuCountMask | kCapabilityUniprocessor);
    capabilities |= static_cast<uint32_t>(config.configuredCPUs) << 16U;
    if (config.configuredCPUs == 1U) capabilities |= kCapabilityUniprocessor;
    put32(page, kCpuCapabilitiesOffset, capabilities);
    page[kConfiguredCpuOffset] = config.configuredCPUs;

    page[kUserPageShiftOffset] = config.userPageShift;
    put16(page, kCacheLineSizeOffset, config.cacheLineSize);
    page[kActiveCpuOffset] = config.activeCPUs;
    page[kPhysicalCpuOffset] = config.physicalCPUs;
    page[kLogicalCpuOffset] = config.logicalCPUs;
    page[kKernelPageShiftOffset] = config.kernelPageShift;
    put64(page, kMemorySizeOffset, config.memorySize);
    put32(page, kCpuFamilyOffset, config.cpuFamily);
    put32(page, kDeveloperFirmwareOffset, config.developerFirmware);

    status = memory.map(kAddress, kSize, MemoryAccess::Read | MemoryAccess::Write);
    if (!status) return status;
    status = memory.write(kAddress, std::span<const uint8_t>(page));
    if (!status) return status;
    return memory.protect(kAddress, kSize, MemoryAccess::Read);
}

}  // namespace mosaic::legacy32
