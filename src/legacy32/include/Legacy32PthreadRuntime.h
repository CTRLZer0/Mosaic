#pragma once

#include <cstdint>
#include <unordered_set>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;

class Legacy32PthreadRuntime final {
  public:
    explicit Legacy32PthreadRuntime(AOT32MemoryArena& memory) : memory_(memory) {}

    core::Status lockMutex(uint32_t guestMutex, int32_t& result);
    core::Status unlockMutex(uint32_t guestMutex, int32_t& result);

  private:
    AOT32MemoryArena& memory_;
    std::unordered_set<uint32_t> lockedMutexes_;
};

} // namespace mosaic::legacy32
