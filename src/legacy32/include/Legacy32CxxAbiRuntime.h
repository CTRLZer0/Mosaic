#pragma once

#include <cstdint>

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

    core::Status dynamicCast(Arm32State& state);

private:
    AOT32MemoryArena& memory_;
    const Dyld32PlatformImportRegistry& imports_;
};

} // namespace mosaic::legacy32
