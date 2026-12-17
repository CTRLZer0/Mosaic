// Mosaic — Win32 translated guest heap arena.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32GuestHeap.h"

#if defined(_WIN32)

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

namespace mosaic::runtime::detail {
namespace {

bool powerOfTwo(size_t value) {
    return value != 0 && (value & (value - 1U)) == 0;
}

size_t alignUp(size_t value, size_t alignment) {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

}  // namespace

struct Win32GuestHeap::Impl {
    struct Block {
        size_t offset = 0;
        size_t size = 0;
        bool free = true;
    };

    uint8_t* base = nullptr;
    size_t capacity = 0;
    size_t pageSize = 4096;
    bool fullyCommitted = false;
    mutable std::mutex mutex;
    std::vector<Block> blocks;

    bool commit(size_t offset, size_t size) {
        if (size == 0 || fullyCommitted) return true;
        const size_t first = offset & ~(pageSize - 1U);
        if (offset > (std::numeric_limits<size_t>::max)() - size) return false;
        const size_t end = alignUp(offset + size, pageSize);
        if (end > capacity) return false;
        return VirtualAlloc(base + first, end - first,
                            MEM_COMMIT, PAGE_READWRITE) != nullptr;
    }
};

Win32GuestHeap::Win32GuestHeap() = default;

Win32GuestHeap::~Win32GuestHeap() {
    if (impl_ && impl_->base) VirtualFree(impl_->base, 0, MEM_RELEASE);
}
core::Status Win32GuestHeap::initialize(size_t capacity) {
    if (impl_ || capacity == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "guest heap is already initialized or empty");
    }
    SYSTEM_INFO systemInfo{};
    GetSystemInfo(&systemInfo);
    const size_t pageSize = static_cast<size_t>(systemInfo.dwPageSize);
    if (!powerOfTwo(pageSize) || capacity > (std::numeric_limits<size_t>::max)() - pageSize) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "invalid Win32 page size or heap capacity");
    }
    capacity = alignUp(capacity, pageSize);
    // Commit the whole reservation up front. The guest heap is included as a
    // translated memory region; leaving most of it PAGE_NOACCESS makes every
    // guest memory access fail the all-regions-backed fast-path validation and
    // forces a VirtualQuery on each load/store. Windows commits zero pages
    // lazily, so this costs virtual commit charge rather than physical RAM.
    void* mapping = VirtualAlloc(nullptr, capacity,
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    bool fullyCommitted = mapping != nullptr;
    if (mapping == nullptr) {
        mapping = VirtualAlloc(nullptr, capacity, MEM_RESERVE, PAGE_NOACCESS);
    }
    if (!mapping) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to reserve translated guest heap");
    }
    auto state = std::make_unique<Impl>();
    state->base = static_cast<uint8_t*>(mapping);
    state->capacity = capacity;
    state->pageSize = pageSize;
    state->fullyCommitted = fullyCommitted;
    state->blocks.push_back({0, capacity, true});
    impl_ = std::move(state);
    return core::Status::ok();
}
uint64_t Win32GuestHeap::allocate(size_t size, size_t alignment) {
    if (!impl_ || !powerOfTwo(alignment)) return 0;
    if (size == 0) size = 1;
    std::lock_guard lock(impl_->mutex);
    for (size_t index = 0; index < impl_->blocks.size(); ++index) {
        const auto block = impl_->blocks[index];
        if (!block.free || block.offset > (std::numeric_limits<size_t>::max)() - alignment) continue;
        const size_t aligned = alignUp(block.offset, alignment);
        if (aligned < block.offset || aligned - block.offset > block.size) continue;
        const size_t prefix = aligned - block.offset;
        if (size > block.size - prefix) continue;
        if (!impl_->commit(aligned, size)) continue;

        std::vector<Impl::Block> replacement;
        if (prefix != 0) replacement.push_back({block.offset, prefix, true});
        replacement.push_back({aligned, size, false});
        const size_t suffix = block.size - prefix - size;
        if (suffix != 0) replacement.push_back({aligned + size, suffix, true});
        impl_->blocks.erase(impl_->blocks.begin() + static_cast<ptrdiff_t>(index));
        impl_->blocks.insert(impl_->blocks.begin() + static_cast<ptrdiff_t>(index),
                             replacement.begin(), replacement.end());
        return reinterpret_cast<uint64_t>(impl_->base + aligned);
    }
    return 0;
}
uint64_t Win32GuestHeap::calloc(size_t count, size_t size) {
    if (count != 0 && size > (std::numeric_limits<size_t>::max)() / count) return 0;
    const size_t bytes = count * size;
    const uint64_t address = allocate(bytes == 0 ? 1 : bytes);
    if (address != 0 && bytes != 0) {
        std::memset(reinterpret_cast<void*>(address), 0, bytes);
    }
    return address;
}

size_t Win32GuestHeap::allocationSize(uint64_t address) const {
    if (!impl_ || address < guestBase()) return 0;
    const size_t offset = static_cast<size_t>(address - guestBase());
    std::lock_guard lock(impl_->mutex);
    for (const auto& block : impl_->blocks) {
        if (!block.free && block.offset == offset) return block.size;
    }
    return 0;
}

uint64_t Win32GuestHeap::reallocate(uint64_t address, size_t size) {
    if (address == 0) return allocate(size);
    if (size == 0) {
        release(address);
        return 0;
    }
    const size_t oldSize = allocationSize(address);
    if (oldSize == 0) return 0;
    if (size <= oldSize) return address;
    const uint64_t replacement = allocate(size);
    if (replacement == 0) return 0;
    std::memcpy(reinterpret_cast<void*>(replacement),
                reinterpret_cast<const void*>(address), oldSize);
    release(address);
    return replacement;
}

bool Win32GuestHeap::release(uint64_t address) {
    if (!impl_ || address < guestBase()) return false;
    const size_t offset = static_cast<size_t>(address - guestBase());
    std::lock_guard lock(impl_->mutex);
    for (size_t index = 0; index < impl_->blocks.size(); ++index) {
        auto& block = impl_->blocks[index];
        if (block.free || block.offset != offset) continue;
        block.free = true;
        if (index + 1 < impl_->blocks.size() && impl_->blocks[index + 1].free) {
            block.size += impl_->blocks[index + 1].size;
            impl_->blocks.erase(impl_->blocks.begin() + static_cast<ptrdiff_t>(index + 1));
        }
        if (index != 0 && impl_->blocks[index - 1].free) {
            impl_->blocks[index - 1].size += block.size;
            impl_->blocks.erase(impl_->blocks.begin() + static_cast<ptrdiff_t>(index));
        }
        return true;
    }
    return false;
}
bool Win32GuestHeap::contains(uint64_t address, size_t size) const noexcept {
    if (!impl_ || address < guestBase()) return false;
    const uint64_t offset = address - guestBase();
    if (offset > impl_->capacity) return false;
    return size <= impl_->capacity - static_cast<size_t>(offset);
}

uint64_t Win32GuestHeap::guestBase() const noexcept {
    return impl_ ? reinterpret_cast<uint64_t>(impl_->base) : 0;
}

uint8_t* Win32GuestHeap::hostBase() const noexcept {
    return impl_ ? impl_->base : nullptr;
}

size_t Win32GuestHeap::capacity() const noexcept {
    return impl_ ? impl_->capacity : 0;
}

}  // namespace mosaic::runtime::detail

#endif
