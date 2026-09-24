#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;

class Legacy32PthreadRuntime final {
  public:
    explicit Legacy32PthreadRuntime(AOT32MemoryArena& memory) : memory_(memory) {}

    core::Status initializeMutex(uint32_t guestMutex, uint32_t guestAttributes, int32_t& result);
    core::Status destroyMutex(uint32_t guestMutex, int32_t& result);
    core::Status lockMutex(uint32_t guestMutex, int32_t& result, uint32_t owner = 1U);
    core::Status unlockMutex(uint32_t guestMutex, int32_t& result, uint32_t owner = 1U);
    core::Status initializeMutexAttributes(uint32_t guestAttributes, int32_t& result);
    core::Status setMutexAttributeType(uint32_t guestAttributes, int32_t type, int32_t& result);
    core::Status initializeCondition(uint32_t guestCondition, uint32_t guestAttributes,
                                     int32_t& result);
    core::Status destroyCondition(uint32_t guestCondition, int32_t& result);
    core::Status signalCondition(uint32_t guestCondition, int32_t& result);
    core::Status broadcastCondition(uint32_t guestCondition, int32_t& result);
    core::Status beginConditionWait(uint32_t guestCondition, uint32_t guestMutex, int32_t& result,
                                    uint32_t owner = 1U);
    core::Status waitCondition(uint32_t guestCondition, uint32_t guestMutex, int32_t& result,
                               uint32_t owner = 1U);
    [[nodiscard]] bool mutexLocked(uint32_t guestMutex) const noexcept {
        return lockedMutexes_.contains(guestMutex);
    }

  private:
    AOT32MemoryArena& memory_;
    std::unordered_set<uint32_t> initializedMutexes_;
    std::unordered_set<uint32_t> lockedMutexes_;
    std::unordered_map<uint32_t, int32_t> mutexAttributeTypes_;
    std::unordered_map<uint32_t, int32_t> mutexTypes_;
    std::unordered_map<uint32_t, uint32_t> mutexOwners_;
    std::unordered_map<uint32_t, uint32_t> mutexDepths_;
    std::unordered_set<uint32_t> observedConditions_;
};

} // namespace mosaic::legacy32
