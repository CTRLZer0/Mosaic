/*
 * Mosaic — native AOT32 file-backed execution contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Executor.h>
#include <AOT32GraphBuilder.h>
#include <AOT32Image.h>
#include <AOT32Linker.h>
#include <AOT32MemoryArena.h>
#include <AOT32NativeInvoker.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

using namespace mosaic::legacy32;

int main() {
#if !defined(__aarch64__) && !defined(_M_ARM64)
    return 0;
#else
    GuestAddressSpace source;
    const auto rw = MemoryAccess::Read | MemoryAccess::Write;
    assert(source.map(0x1000U, GuestAddressSpace::kPageSize, rw));

    // ARM state:
    //   mov r0,#42     ; process exit code
    //   mov r12,#1     ; Darwin SYS_exit
    //   svc #0x80
    constexpr std::array<uint8_t, 16> code{
        0x2a, 0x00, 0xa0, 0xe3,
        0x01, 0xc0, 0xa0, 0xe3,
        0x80, 0x00, 0x00, 0xef,
        0xfe, 0xff, 0xff, 0xea, // b . (static SVC fallthrough only)
    };
    assert(source.write(0x1000U, std::span<const uint8_t>(code)));
    assert(source.protect(0x1000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));

    const auto registers = AOT32RegisterMap::mosaicDefault();
    AOT32CompiledGraph graph;
    AOT32GraphBuildConfig graphConfig;
    assert(AOT32GraphBuilder::build(source, {0x1000U, AOT32BlockMode::Arm},
                                    graphConfig, registers, graph));

    AOT32Artifact artifact;
    AOT32LinkConfig linkConfig;
    linkConfig.guestPreferredBase = 0x1000U;
    assert(AOT32Linker::link(graph, registers, linkConfig, artifact));
    assert(AOT32Image::validate(artifact));

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("mosaic-aot32-native-" + std::to_string(nonce) + ".mo32");
    assert(AOT32Image::write(path.string(), artifact));

    AOT32MemoryArena memory;
    assert(memory.populate(source));
    AOT32NativeInvoker invoker(memory);
    assert(invoker.load(path.string(), artifact));

    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(memory, vfs);
    Arm32State state;
    AOT32ExecuteResult result;
    assert(AOT32Executor::run(artifact, state, invoker, syscalls, {}, result));
    assert(result.exited);
    assert(result.exitCode == 42);
    assert(result.runtimeBoundaries == 1U);
    assert(result.finalPC == 0x1008U);

    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return 0;
#endif
}
