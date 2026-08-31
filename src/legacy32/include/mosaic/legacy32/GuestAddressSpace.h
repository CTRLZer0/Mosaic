/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: sparse, bounds-checked 32-bit guest virtual address space.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

enum class MemoryAccess : uint8_t {
    Read = 1U << 0U,
    Write = 1U << 1U,
    Execute = 1U << 2U,
};

constexpr MemoryAccess operator|(MemoryAccess lhs, MemoryAccess rhs) {
    return static_cast<MemoryAccess>(static_cast<uint8_t>(lhs) | static_cast<uint8_t>(rhs));
}

constexpr bool hasAccess(MemoryAccess value, MemoryAccess required) {
    return (static_cast<uint8_t>(value) & static_cast<uint8_t>(required)) ==
           static_cast<uint8_t>(required);
}

struct MemoryRegionInfo {
    uint32_t address = 0;
    uint32_t size = 0;
    MemoryAccess access = MemoryAccess::Read;
};

class GuestAddressSpace {
public:
    static constexpr uint32_t kPageSize = 4096;
    static constexpr uint64_t kAddressSpaceSize = uint64_t{1} << 32U;
    static constexpr uint64_t kMaximumCommittedBytes = uint64_t{1536} * 1024U * 1024U;

    class ReadLease {
    public:
        ReadLease() = default;
        ReadLease(ReadLease&&) noexcept = default;
        ReadLease& operator=(ReadLease&&) noexcept = default;
        ReadLease(const ReadLease&) = delete;
        ReadLease& operator=(const ReadLease&) = delete;

        std::span<const uint8_t> bytes() const { return bytes_; }
        explicit operator bool() const { return !bytes_.empty(); }

    private:
        friend class GuestAddressSpace;
        ReadLease(std::shared_lock<std::shared_mutex>&& lock,
                  std::span<const uint8_t> bytes)
            : lock_(std::move(lock)), bytes_(bytes) {}

        std::shared_lock<std::shared_mutex> lock_;
        std::span<const uint8_t> bytes_;
    };

    class WriteLease {
    public:
        WriteLease() = default;
        WriteLease(WriteLease&&) noexcept = default;
        WriteLease& operator=(WriteLease&&) noexcept = default;
        WriteLease(const WriteLease&) = delete;
        WriteLease& operator=(const WriteLease&) = delete;

        std::span<uint8_t> bytes() const { return bytes_; }
        explicit operator bool() const { return !bytes_.empty(); }

    private:
        friend class GuestAddressSpace;
        WriteLease(std::unique_lock<std::shared_mutex>&& lock,
                   std::span<uint8_t> bytes)
            : lock_(std::move(lock)), bytes_(bytes) {}

        std::unique_lock<std::shared_mutex> lock_;
        std::span<uint8_t> bytes_;
    };

    core::Status map(uint32_t address, uint32_t size, MemoryAccess access);
    core::Status unmap(uint32_t address, uint32_t size);
    core::Status protect(uint32_t address, uint32_t size, MemoryAccess access);

    core::Status read(uint32_t address, std::span<uint8_t> out) const;
    core::Status write(uint32_t address, std::span<const uint8_t> data);
    core::Status pinRead(uint32_t address, size_t size, ReadLease& out) const;
    core::Status pinWrite(uint32_t address, size_t size, WriteLease& out);

    core::Status readCString(uint32_t address, size_t maximumBytes, std::string& out) const;
    core::Status validate(uint32_t address, size_t size, MemoryAccess access) const;

    std::vector<MemoryRegionInfo> regions() const;
    uint64_t committedBytes() const;

private:
    struct Mapping {
        uint32_t address = 0;
        uint32_t size = 0;
        MemoryAccess access = MemoryAccess::Read;
        std::vector<uint8_t> bytes;
    };

    static bool pageAligned(uint32_t value) { return (value & (kPageSize - 1U)) == 0; }
    static bool rangeFits32(uint32_t address, size_t size);

    Mapping* findMappingLocked(uint32_t address, size_t size);
    const Mapping* findMappingLocked(uint32_t address, size_t size) const;

    mutable std::shared_mutex mutex_;
    std::vector<Mapping> mappings_;
    uint64_t committedBytes_ = 0;
};

}  // namespace mosaic::legacy32
