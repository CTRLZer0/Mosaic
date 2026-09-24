#pragma once

#include <cstdint>
#include <unordered_map>

#include <Arm32State.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Dyld32PlatformImportRegistry;

// Guest-side Itanium C++ ABI services for historical ARMv7 applications.
// The runtime interprets guest RTTI metadata directly; no host C++ object or
// host type_info pointer is ever mixed with the 32-bit ABI.
class Legacy32CxxAbiRuntime final {
public:
    Legacy32CxxAbiRuntime(AOT32MemoryArena& memory,
                          const Dyld32PlatformImportRegistry& imports)
        : memory_(memory), imports_(imports) {}

    enum class GuardAcquireResult : uint8_t {
        Initialized,
        Acquired,
        Pending,
    };

    core::Status dynamicCast(Arm32State& state);
    core::Status guardAcquire(uint32_t guardAddress, uint32_t owner,
                              GuardAcquireResult& result);
    core::Status guardRelease(uint32_t guardAddress);
    core::Status guardAbort(uint32_t guardAddress);

private:
    AOT32MemoryArena& memory_;
    const Dyld32PlatformImportRegistry& imports_;
    std::unordered_map<uint32_t, uint32_t> guardOwners_;
};

} // namespace mosaic::legacy32
