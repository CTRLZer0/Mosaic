#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_set>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Legacy32GuestHeap;

class Legacy32BlockRuntime final {
  public:
    Legacy32BlockRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap)
        : memory_(memory), heap_(heap) {}

    [[nodiscard]] static bool isConcreteIdentity(std::string_view symbol) noexcept;

    core::Status objectAssign(uint32_t destination, uint32_t object, uint32_t flags);
    core::Status objectDispose(uint32_t object, uint32_t flags);

  private:
    core::Status assignByref(uint32_t destination, uint32_t object);
    core::Status disposeByref(uint32_t object);
    core::Status readWord(uint32_t address, uint32_t& value) const;
    core::Status writeWord(uint32_t address, uint32_t value);

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    std::unordered_set<uint32_t> promotedByrefs_;
    std::unordered_set<uint32_t> releasedByrefs_;
};

} // namespace mosaic::legacy32
