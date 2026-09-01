/*
 * Mosaic — ARM32 Darwin process bootstrap contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Darwin32ProcessBootstrap.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <string>

using namespace mosaic::legacy32;

namespace {

uint32_t read32(const GuestAddressSpace& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, std::span<uint8_t>(bytes)));
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

std::string readString(const GuestAddressSpace& memory, uint32_t address) {
    std::string value;
    assert(memory.readCString(address, 4096, value));
    return value;
}

}  // namespace

int main() {
    GuestAddressSpace memory;
    ImageLoader loader(memory);

    InitialStack stack;
    assert(loader.reserveStack(64U * 1024U, stack, 0x2F000000U));
    assert(stack.size == 64U * 1024U);
    assert(stack.guardLow + GuestAddressSpace::kPageSize == stack.base);
    assert(stack.base + stack.size == stack.guardHigh);
    assert(stack.stackPointer == stack.guardHigh - 16U);
    assert(!memory.validate(stack.guardLow, GuestAddressSpace::kPageSize,
                            MemoryAccess::Read));
    assert(memory.validate(stack.base, stack.size,
                           MemoryAccess::Read | MemoryAccess::Write));
    assert(!memory.validate(stack.guardHigh, GuestAddressSpace::kPageSize,
                            MemoryAccess::Read));

    Darwin32ProcessArguments arguments;
    arguments.executablePath = "/Applications/Oracle.app/Oracle";
    arguments.arguments = {"--compat", "fixture.dat"};
    arguments.environment = {"HOME=/var/mobile", "TMPDIR=/tmp"};
    arguments.apple = {"MOSAIC_LEGACY32=1"};

    Darwin32BootstrapLayout layout;
    assert(Darwin32ProcessBootstrap::buildInitialStack(memory, stack, arguments, layout));
    assert((layout.stackPointer & 15U) == 0U);
    assert(layout.argc == 3U);
    assert(read32(memory, layout.stackPointer) == 3U);
    assert(layout.argvAddress == layout.stackPointer + 4U);

    const uint32_t argv0 = read32(memory, layout.argvAddress + 0U);
    const uint32_t argv1 = read32(memory, layout.argvAddress + 4U);
    const uint32_t argv2 = read32(memory, layout.argvAddress + 8U);
    assert(read32(memory, layout.argvAddress + 12U) == 0U);
    assert(readString(memory, argv0) == arguments.executablePath);
    assert(readString(memory, argv1) == "--compat");
    assert(readString(memory, argv2) == "fixture.dat");

    const uint32_t env0 = read32(memory, layout.envpAddress + 0U);
    const uint32_t env1 = read32(memory, layout.envpAddress + 4U);
    assert(read32(memory, layout.envpAddress + 8U) == 0U);
    assert(readString(memory, env0) == "HOME=/var/mobile");
    assert(readString(memory, env1) == "TMPDIR=/tmp");

    const uint32_t apple0 = read32(memory, layout.appleAddress + 0U);
    const uint32_t apple1 = read32(memory, layout.appleAddress + 4U);
    const uint32_t apple2 = read32(memory, layout.appleAddress + 8U);
    const uint32_t apple3 = read32(memory, layout.appleAddress + 12U);
    assert(read32(memory, layout.appleAddress + 16U) == 0U);
    assert(readString(memory, apple0) ==
           "executable_path=/Applications/Oracle.app/Oracle");
    assert(readString(memory, apple1).starts_with("main_stack=0x"));
    assert(readString(memory, apple2) == "pfz=0xffffffff");
    assert(readString(memory, apple3) == "MOSAIC_LEGACY32=1");

    Darwin32ProcessArguments invalid;
    Darwin32BootstrapLayout ignored;
    assert(!Darwin32ProcessBootstrap::buildInitialStack(memory, stack, invalid, ignored));
    return 0;
}
