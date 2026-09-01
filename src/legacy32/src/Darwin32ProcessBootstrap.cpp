/*
 * Mosaic — legacy iOS ARM32 process bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Darwin32ProcessBootstrap.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumVectorEntries = 4096;
constexpr size_t kMaximumBootstrapStringBytes = 1024U * 1024U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint32_t alignDown16(uint32_t value) {
    return value & ~uint32_t{15};
}

std::string hex32(uint32_t value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "0x00000000";
    for (unsigned nibble = 0; nibble < 8U; ++nibble) {
        out[9U - nibble] = digits[(value >> (nibble * 4U)) & 0xFU];
    }
    return out;
}

void appendLE32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
}

core::Status validateTextVector(const std::vector<std::string>& values,
                                size_t& totalStringBytes) {
    if (values.size() > kMaximumVectorEntries) {
        return invalid("Darwin32 bootstrap vector exceeds entry limit");
    }
    for (const auto& value : values) {
        if (value.find('\0') != std::string::npos) {
            return invalid("Darwin32 bootstrap string contains an embedded NUL");
        }
        if (value.size() >= std::numeric_limits<uint32_t>::max()) {
            return invalid("Darwin32 bootstrap string exceeds 32-bit size range");
        }
        const size_t required = value.size() + 1U;
        if (required > kMaximumBootstrapStringBytes - totalStringBytes) {
            return invalid("Darwin32 bootstrap strings exceed safety limit");
        }
        totalStringBytes += required;
    }
    return core::Status::ok();
}

core::Status placeStrings(GuestAddressSpace& memory,
                          uint32_t stackBase,
                          const std::vector<std::string>& strings,
                          uint32_t& cursor,
                          std::vector<uint32_t>& addresses) {
    addresses.assign(strings.size(), 0);
    for (size_t reverse = strings.size(); reverse > 0; --reverse) {
        const size_t index = reverse - 1U;
        const auto& value = strings[index];
        const uint64_t required = static_cast<uint64_t>(value.size()) + 1U;
        if (required > cursor || cursor - required < stackBase) {
            return invalid("Darwin32 initial strings exceed reserved stack");
        }
        cursor -= static_cast<uint32_t>(required);
        addresses[index] = cursor;

        std::vector<uint8_t> bytes(value.begin(), value.end());
        bytes.push_back(0);
        auto status = memory.write(cursor, std::span<const uint8_t>(bytes));
        if (!status) return status;
    }
    return core::Status::ok();
}

}  // namespace

core::Status Darwin32ProcessBootstrap::buildInitialStack(
    GuestAddressSpace& memory,
    const InitialStack& stack,
    const Darwin32ProcessArguments& arguments,
    Darwin32BootstrapLayout& out) {
    out = {};
    if (arguments.executablePath.empty()) {
        return invalid("Darwin32 bootstrap requires an executable path");
    }
    if (stack.size == 0 || stack.base == 0 ||
        static_cast<uint64_t>(stack.base) + stack.size != stack.guardHigh ||
        stack.guardLow + GuestAddressSpace::kPageSize != stack.base) {
        return invalid("Darwin32 bootstrap requires a coherent guarded stack");
    }
    if ((stack.base & (GuestAddressSpace::kPageSize - 1U)) != 0 ||
        (stack.guardHigh & (GuestAddressSpace::kPageSize - 1U)) != 0) {
        return invalid("Darwin32 stack boundaries are not page aligned");
    }
    if (!memory.validate(stack.base, stack.size,
                         MemoryAccess::Read | MemoryAccess::Write)) {
        return invalid("Darwin32 bootstrap stack is not writable guest memory");
    }

    std::vector<std::string> argv;
    argv.reserve(arguments.arguments.size() + 1U);
    argv.push_back(arguments.executablePath);
    argv.insert(argv.end(), arguments.arguments.begin(), arguments.arguments.end());

    std::vector<std::string> apple;
    apple.reserve(arguments.apple.size() + 3U);
    apple.push_back("executable_path=" + arguments.executablePath);

    const uint64_t totalStackSpan = static_cast<uint64_t>(stack.size) +
                                    2U * GuestAddressSpace::kPageSize;
    if (totalStackSpan > std::numeric_limits<uint32_t>::max()) {
        return invalid("Darwin32 main_stack span exceeds 32-bit range");
    }
    apple.push_back("main_stack=" + hex32(stack.guardHigh) + "," +
                    hex32(stack.size) + "," + hex32(stack.guardLow) + "," +
                    hex32(static_cast<uint32_t>(totalStackSpan)));
    apple.push_back("pfz=0xffffffff");
    apple.insert(apple.end(), arguments.apple.begin(), arguments.apple.end());

    size_t totalStringBytes = 0;
    auto status = validateTextVector(argv, totalStringBytes);
    if (!status) return status;
    if (!(status = validateTextVector(arguments.environment, totalStringBytes))) return status;
    if (!(status = validateTextVector(apple, totalStringBytes))) return status;

    uint32_t cursor = stack.guardHigh - 16U;
    std::vector<uint32_t> argvPointers;
    std::vector<uint32_t> envPointers;
    std::vector<uint32_t> applePointers;
    if (!(status = placeStrings(memory, stack.base, apple, cursor, applePointers))) return status;
    if (!(status = placeStrings(memory, stack.base, arguments.environment,
                                cursor, envPointers))) return status;
    if (!(status = placeStrings(memory, stack.base, argv, cursor, argvPointers))) return status;

    const uint64_t wordCount = 1U + argvPointers.size() + 1U +
                               envPointers.size() + 1U + applePointers.size() + 1U;
    if (wordCount > std::numeric_limits<uint32_t>::max() / sizeof(uint32_t)) {
        return invalid("Darwin32 bootstrap pointer vectors exceed 32-bit range");
    }
    const uint32_t frameBytes = static_cast<uint32_t>(wordCount * sizeof(uint32_t));
    if (frameBytes > cursor || cursor - frameBytes < stack.base) {
        return invalid("Darwin32 initial pointer frame exceeds reserved stack");
    }
    const uint32_t frameStart = alignDown16(cursor - frameBytes);
    if (frameStart < stack.base) {
        return invalid("Darwin32 aligned initial frame exceeds reserved stack");
    }

    std::vector<uint8_t> frame;
    frame.reserve(frameBytes);
    appendLE32(frame, static_cast<uint32_t>(argvPointers.size()));
    const uint32_t argvAddress = frameStart + sizeof(uint32_t);
    for (uint32_t pointer : argvPointers) appendLE32(frame, pointer);
    appendLE32(frame, 0);
    const uint32_t envpAddress = frameStart + static_cast<uint32_t>(frame.size());
    for (uint32_t pointer : envPointers) appendLE32(frame, pointer);
    appendLE32(frame, 0);
    const uint32_t appleAddress = frameStart + static_cast<uint32_t>(frame.size());
    for (uint32_t pointer : applePointers) appendLE32(frame, pointer);
    appendLE32(frame, 0);

    if (frame.size() != frameBytes) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Darwin32 bootstrap frame size accounting diverged");
    }
    status = memory.write(frameStart, std::span<const uint8_t>(frame));
    if (!status) return status;

    out.stackPointer = frameStart;
    out.argc = static_cast<uint32_t>(argvPointers.size());
    out.argvAddress = argvAddress;
    out.envpAddress = envpAddress;
    out.appleAddress = appleAddress;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
