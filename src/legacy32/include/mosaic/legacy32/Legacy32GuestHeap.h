#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32MemoryArena.h>

namespace mosaic::legacy32 {

class Legacy32GuestHeap {
public:
    explicit Legacy32GuestHeap(AOT32MemoryArena& memory) : memory_(memory) {}
    ~Legacy32GuestHeap();

    core::Status initialize();
    core::Status allocate(size_t size, uint32_t& address);
    core::Status allocateZeroed(size_t count, size_t size, uint32_t& address);
    core::Status reallocate(uint32_t oldAddress, size_t size, uint32_t& address);
    core::Status deallocate(uint32_t address);

    [[nodiscard]] uint32_t baseAddress() const { return baseAddress_; }
    [[nodiscard]] uint32_t size() const { return size_; }

private:
    struct FreeBlock { uint32_t address = 0; uint32_t size = 0; };
    void mergeFreeBlocks();

    AOT32MemoryArena& memory_;
    uint32_t baseAddress_ = 0;
    uint32_t size_ = 0;
    std::vector<FreeBlock> freeBlocks_;
    std::map<uint32_t, uint32_t> allocations_;
};

}  // namespace mosaic::legacy32
