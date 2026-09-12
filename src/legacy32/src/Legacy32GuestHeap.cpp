#include <mosaic/legacy32/Legacy32GuestHeap.h>

#include <algorithm>
#include <cstring>
#include <limits>

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kHeapSize = 128U * 1024U * 1024U;
constexpr uint32_t kHeapCandidates[] = {0x30000000U, 0x38000000U};
constexpr uint32_t kAllocationAlignment = 16U;

bool alignAllocation(size_t requested, uint32_t& size) {
    if (requested == 0) requested = 1;
    if (requested > std::numeric_limits<uint32_t>::max() - (kAllocationAlignment - 1U)) return false;
    const uint64_t aligned = (static_cast<uint64_t>(requested) + kAllocationAlignment - 1U) &
                             ~static_cast<uint64_t>(kAllocationAlignment - 1U);
    if (aligned > std::numeric_limits<uint32_t>::max()) return false;
    size = static_cast<uint32_t>(aligned);
    return true;
}

}  // namespace

Legacy32GuestHeap::~Legacy32GuestHeap() {
    if (baseAddress_ != 0 && size_ != 0) {
        (void)memory_.unmapDataRegion(baseAddress_, size_);
    }
}

core::Status Legacy32GuestHeap::initialize() {
    if (baseAddress_ != 0) return core::Status::ok();
    if (!memory_.reserved() || memory_.hostPageSize() == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 guest heap requires a populated AOT32 arena");
    }
    for (uint32_t candidate : kHeapCandidates) {
        const auto status = memory_.mapDataRegion(
            candidate, kHeapSize, MemoryAccess::Read | MemoryAccess::Write);
        if (status) {
            baseAddress_ = candidate;
            size_ = kHeapSize;
            freeBlocks_.push_back({candidate, kHeapSize});
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::IntegrityFailure) return status;
    }
    return core::Status::error(core::StatusCode::ResourceExhausted,
                               "Legacy32 could not reserve a collision-free guest heap");
}

core::Status Legacy32GuestHeap::allocate(size_t requested, uint32_t& address) {
    address = 0;
    auto status = initialize();
    if (!status) return status;
    uint32_t allocationSize = 0;
    if (!alignAllocation(requested, allocationSize)) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 guest allocation exceeds 32-bit size limits");
    }
    for (size_t index = 0; index < freeBlocks_.size(); ++index) {
        auto& block = freeBlocks_[index];
        if (block.size < allocationSize) continue;
        address = block.address;
        block.address += allocationSize;
        block.size -= allocationSize;
        if (block.size == 0) freeBlocks_.erase(freeBlocks_.begin() + static_cast<ptrdiff_t>(index));
        allocations_.emplace(address, allocationSize);
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::ResourceExhausted,
                               "Legacy32 guest heap is exhausted");
}

core::Status Legacy32GuestHeap::allocateZeroed(size_t count, size_t elementSize,
                                                uint32_t& address) {
    address = 0;
    if (count != 0 && elementSize > std::numeric_limits<size_t>::max() / count) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 calloc size overflows");
    }
    const size_t bytes = count * elementSize;
    auto status = allocate(bytes, address);
    if (!status) return status;
    const auto found = allocations_.find(address);
    if (found == allocations_.end()) return core::Status::error(core::StatusCode::InternalError,
                                                                 "Legacy32 heap lost allocation metadata");
    std::memset(memory_.base() + address, 0, found->second);
    return core::Status::ok();
}

core::Status Legacy32GuestHeap::reallocate(uint32_t oldAddress, size_t requested,
                                            uint32_t& address) {
    address = 0;
    if (oldAddress == 0) return allocate(requested, address);
    if (requested == 0) {
        auto status = deallocate(oldAddress);
        address = 0;
        return status;
    }
    const auto found = allocations_.find(oldAddress);
    if (found == allocations_.end()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 realloc received an unknown guest pointer");
    }
    const uint32_t oldSize = found->second;
    uint32_t newAddress = 0;
    auto status = allocate(requested, newAddress);
    if (!status) return status;
    const auto newFound = allocations_.find(newAddress);
    const size_t copySize = std::min<size_t>(oldSize, newFound->second);
    std::memmove(memory_.base() + newAddress, memory_.base() + oldAddress, copySize);
    status = deallocate(oldAddress);
    if (!status) {
        (void)deallocate(newAddress);
        return status;
    }
    address = newAddress;
    return core::Status::ok();
}

core::Status Legacy32GuestHeap::deallocate(uint32_t address) {
    if (address == 0) return core::Status::ok();
    const auto found = allocations_.find(address);
    if (found == allocations_.end()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 free received an unknown guest pointer");
    }
    freeBlocks_.push_back({found->first, found->second});
    allocations_.erase(found);
    mergeFreeBlocks();
    return core::Status::ok();
}

void Legacy32GuestHeap::mergeFreeBlocks() {
    std::sort(freeBlocks_.begin(), freeBlocks_.end(),
              [](const FreeBlock& lhs, const FreeBlock& rhs) { return lhs.address < rhs.address; });
    std::vector<FreeBlock> merged;
    for (const auto& block : freeBlocks_) {
        if (!merged.empty() &&
            static_cast<uint64_t>(merged.back().address) + merged.back().size == block.address) {
            merged.back().size += block.size;
        } else {
            merged.push_back(block);
        }
    }
    freeBlocks_ = std::move(merged);
}

}  // namespace mosaic::legacy32
