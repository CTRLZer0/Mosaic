#pragma once

#include <cstdint>
#include <string_view>

#include <Arm32State.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;

class Legacy32SecurityRuntime final {
public:
    explicit Legacy32SecurityRuntime(AOT32MemoryArena& memory) : memory_(memory) {}

    bool handles(std::string_view symbol) const noexcept;
    core::Status invoke(std::string_view symbol, Arm32State& state);

private:
    core::Status itemCopyMatching(Arm32State& state);
    core::Status itemAdd(Arm32State& state);
    core::Status itemUpdate(Arm32State& state);
    core::Status itemDelete(Arm32State& state);
    core::Status randomCopyBytes(Arm32State& state);
    core::Status clearOptionalResult(uint32_t guestAddress);

    AOT32MemoryArena& memory_;
};

} // namespace mosaic::legacy32
