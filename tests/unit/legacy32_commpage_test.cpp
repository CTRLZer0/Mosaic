/*
 * Mosaic — ARM32 Darwin commpage contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Darwin32Commpage.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>

using namespace mosaic::legacy32;

namespace {

uint16_t get16(const std::array<uint8_t, Darwin32Commpage::kSize>& page, size_t offset) {
    return static_cast<uint16_t>(page[offset]) |
           static_cast<uint16_t>(page[offset + 1U] << 8U);
}

uint32_t get32(const std::array<uint8_t, Darwin32Commpage::kSize>& page, size_t offset) {
    return static_cast<uint32_t>(page[offset]) |
           (static_cast<uint32_t>(page[offset + 1U]) << 8U) |
           (static_cast<uint32_t>(page[offset + 2U]) << 16U) |
           (static_cast<uint32_t>(page[offset + 3U]) << 24U);
}

uint64_t get64(const std::array<uint8_t, Darwin32Commpage::kSize>& page, size_t offset) {
    return static_cast<uint64_t>(get32(page, offset)) |
           (static_cast<uint64_t>(get32(page, offset + 4U)) << 32U);
}

}  // namespace

int main() {
    GuestAddressSpace memory;
    Darwin32CommpageConfig config;
    config.configuredCPUs = 2;
    config.activeCPUs = 2;
    config.physicalCPUs = 2;
    config.logicalCPUs = 2;
    config.cacheLineSize = 64;
    config.memorySize = uint64_t{768} * 1024U * 1024U;
    config.cpuCapabilities = 0x00008000U; // Deliberately inconsistent kUP input.

    assert(Darwin32Commpage::install(memory, config));
    assert(memory.validate(Darwin32Commpage::kAddress,
                           Darwin32Commpage::kSize, MemoryAccess::Read));
    assert(!memory.validate(Darwin32Commpage::kAddress,
                            Darwin32Commpage::kSize, MemoryAccess::Write));

    std::array<uint8_t, Darwin32Commpage::kSize> page{};
    assert(memory.read(Darwin32Commpage::kAddress, std::span<uint8_t>(page)));
    assert(get16(page, 0x01EU) == Darwin32Commpage::kLayoutVersion);
    assert(page[0x022U] == 2U);
    const uint32_t capabilities = get32(page, 0x020U);
    assert(((capabilities >> 16U) & 0xFFU) == 2U);
    assert((capabilities & 0x00008000U) == 0U); // kUP cleared for multi-CPU personality.
    assert(page[0x024U] == 12U);
    assert(get16(page, 0x026U) == 64U);
    assert(page[0x034U] == 2U);
    assert(page[0x035U] == 2U);
    assert(page[0x036U] == 2U);
    assert(page[0x037U] == 12U);
    assert(get64(page, 0x038U) == config.memorySize);

    const std::array<uint8_t, 1> mutation = {0xFFU};
    assert(!memory.write(Darwin32Commpage::kAddress,
                         std::span<const uint8_t>(mutation)));

    GuestAddressSpace singleCpuMemory;
    Darwin32CommpageConfig single;
    assert(Darwin32Commpage::install(singleCpuMemory, single));
    std::array<uint8_t, Darwin32Commpage::kSize> singlePage{};
    assert(singleCpuMemory.read(Darwin32Commpage::kAddress,
                                std::span<uint8_t>(singlePage)));
    assert((get32(singlePage, 0x020U) & 0x00008000U) != 0U);

    GuestAddressSpace badMemory;
    Darwin32CommpageConfig invalid = config;
    invalid.configuredCPUs = 0;
    assert(!Darwin32Commpage::install(badMemory, invalid));
    return 0;
}
