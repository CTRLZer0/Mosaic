/*
 * Mosaic — legacy iOS ARM32 process bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation of the Darwin32 initial user stack contract.
 * LiveExec32 was used as a compatibility sanity check for dyld-visible process
 * state; Mosaic owns the stack allocator, layout builder and AOT lifecycle.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/legacy32/ImageLoader.h>

namespace mosaic::legacy32 {

struct Darwin32ProcessArguments {
    std::string executablePath;
    // argv[0] is always executablePath; these are argv[1...].
    std::vector<std::string> arguments;
    std::vector<std::string> environment;
    // Additional dyld apple[] strings. Mosaic inserts coherent executable_path,
    // main_stack and pfz entries before these values.
    std::vector<std::string> apple;
};

struct Darwin32BootstrapLayout {
    uint32_t stackPointer = 0;
    uint32_t argc = 0;
    uint32_t argvAddress = 0;
    uint32_t envpAddress = 0;
    uint32_t appleAddress = 0;
};

class Darwin32ProcessBootstrap {
public:
    static core::Status buildInitialStack(GuestAddressSpace& memory,
                                          const InitialStack& stack,
                                          const Darwin32ProcessArguments& arguments,
                                          Darwin32BootstrapLayout& out);
};

}  // namespace mosaic::legacy32
