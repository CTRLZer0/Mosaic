/*
 * Mosaic — legacy ARM32 Darwin syscall contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32MemoryArena.h>
#include <mosaic/legacy32/Darwin32Syscall.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <unistd.h>

using namespace mosaic::legacy32;

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-legacy32-" + std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto fixture = root / "input.txt";
    {
        std::ofstream stream(fixture, std::ios::binary);
        stream << "hello";
    }

    mosaic::vfs::VirtualFileSystem vfs;
    vfs.mount("/sandbox", root.string());

    GuestAddressSpace memory;
    assert(memory.map(0x1000, 0x2000,
                      MemoryAccess::Read | MemoryAccess::Write));

    const std::string guestPath = "/sandbox/input.txt";
    assert(memory.write(0x1000,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(guestPath.c_str()),
                                 guestPath.size() + 1)));

    Darwin32SyscallDispatcher dispatcher(memory, vfs);
    SyscallOutcome outcome;
    Arm32State state;

    // open(path, O_RDONLY, 0)
    state.r[0] = 0x1000;
    state.r[1] = 0;
    state.r[2] = 0;
    state.r[12] = 5;
    assert(dispatcher.dispatch(state, 0x80, outcome));
    assert(outcome.handled);
    assert((state.cpsr & (1U << 29U)) == 0);
    const uint32_t guestFd = state.r[0];
    assert(guestFd >= 3);

    // read(fd, buffer, 5)
    state = {};
    state.r[0] = guestFd;
    state.r[1] = 0x1200;
    state.r[2] = 5;
    state.r[12] = 3;
    assert(dispatcher.dispatch(state, 0x80, outcome));
    assert(state.r[0] == 5);

    std::array<uint8_t, 5> bytes{};
    const std::array<uint8_t, 5> expected = {'h', 'e', 'l', 'l', 'o'};
    assert(memory.read(0x1200, bytes));
    assert(bytes == expected);

    // close(fd)
    state = {};
    state.r[0] = guestFd;
    state.r[12] = 6;
    assert(dispatcher.dispatch(state, 0x80, outcome));
    assert(state.r[0] == 0);

    // Runtime contract: translated AOT blocks and Darwin services must share
    // one memory backing. Snapshot the sparse preparation memory into the direct
    // arena, then mutate the sparse copy so the two diverge deliberately.
    AOT32MemoryArena arena;
    assert(arena.populate(memory));
    const std::string wrongPath = "/sandbox/missing.txt";
    assert(memory.write(0x1000,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(wrongPath.c_str()),
                                 wrongPath.size() + 1)));

    Darwin32SyscallDispatcher runtimeDispatcher(arena, vfs);
    state = {};
    state.r[0] = 0x1000;
    state.r[1] = 0;
    state.r[2] = 0;
    state.r[12] = 5;
    assert(runtimeDispatcher.dispatch(state, 0x80, outcome));
    assert((state.cpsr & (1U << 29U)) == 0);
    const uint32_t runtimeGuestFd = state.r[0];
    assert(runtimeGuestFd >= 3);

    state = {};
    state.r[0] = runtimeGuestFd;
    state.r[1] = 0x1300;
    state.r[2] = 5;
    state.r[12] = 3;
    assert(runtimeDispatcher.dispatch(state, 0x80, outcome));
    assert(state.r[0] == 5);

    std::array<uint8_t, 5> arenaBytes{};
    assert(arena.read(0x1300, arenaBytes));
    assert(arenaBytes == expected);

    std::array<uint8_t, 5> staleSparse{};
    assert(memory.read(0x1300, staleSparse));
    assert(staleSparse != expected);

    state = {};
    state.r[0] = runtimeGuestFd;
    state.r[12] = 6;
    assert(runtimeDispatcher.dispatch(state, 0x80, outcome));
    assert(state.r[0] == 0);

    // Unknown syscall must fail through Darwin carry semantics, not crash.
    state = {};
    state.r[12] = 0x7fffffffU;
    assert(dispatcher.dispatch(state, 0x80, outcome));
    assert(!outcome.handled);
    assert((state.cpsr & (1U << 29U)) != 0);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
