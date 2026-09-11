// Mosaic — Win32 translated guest heap arena.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <memory>

#include <mosaic/core/Status.h>

namespace mosaic::runtime::detail {

class Win32GuestHeap {
public:
    static constexpr size_t kDefaultCapacity = 2ULL * 1024ULL * 1024ULL * 1024ULL;

    Win32GuestHeap();
    ~Win32GuestHeap();
    Win32GuestHeap(const Win32GuestHeap&) = delete;
    Win32GuestHeap& operator=(const Win32GuestHeap&) = delete;

    core::Status initialize(size_t capacity = kDefaultCapacity);
    uint64_t allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    uint64_t calloc(size_t count, size_t size);
    uint64_t reallocate(uint64_t address, size_t size);
    bool release(uint64_t address);
    size_t allocationSize(uint64_t address) const;
    bool contains(uint64_t address, size_t size = 1) const noexcept;

    uint64_t guestBase() const noexcept;
    uint8_t* hostBase() const noexcept;
    size_t capacity() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::runtime::detail

#endif
