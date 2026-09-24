/*
 * Mosaic — ARM32 guest stdio bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>

#include <mosaic/core/Status.h>
#include <Arm32State.h>

namespace mosaic::legacy32 {
class AOT32MemoryArena;
class Darwin32SyscallDispatcher;
class Legacy32GuestHeap;

class Legacy32GuestStdio {
public:
    Legacy32GuestStdio(AOT32MemoryArena& memory, Legacy32GuestHeap& heap,
                       Darwin32SyscallDispatcher& files)
        : memory_(memory), heap_(heap), files_(files) {}
    ~Legacy32GuestStdio();

    bool handles(std::string_view symbol) const;
    core::Status invoke(std::string_view symbol, Arm32State& state);
    core::Status writeText(uint32_t handle, std::string_view text,
                           size_t& transferred, int& errorNumber);
    core::Status ensureStandardStream(int guestFd, uint32_t& handle);

private:
    struct Stream { int guestFd = -1; bool eof = false; bool error = false; };
    core::Status open(Arm32State& state);
    core::Status close(Arm32State& state);
    core::Status read(Arm32State& state);
    core::Status readLine(Arm32State& state);
    core::Status write(Arm32State& state);
    core::Status seek(Arm32State& state);
    core::Status tell(Arm32State& state);
    core::Status putString(Arm32State& state);
    core::Status putCharacter(Arm32State& state);
    Stream* stream(uint32_t handle);

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    Darwin32SyscallDispatcher& files_;
    std::unordered_map<uint32_t, Stream> streams_;
};
}  // namespace mosaic::legacy32
