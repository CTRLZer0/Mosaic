/*
 * Mosaic — AArch64 guest-call execution contract.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::exec {

enum class GuestMemoryAccess : uint8_t {
    Read = 1,
    Write = 2,
    Execute = 4,
};

constexpr GuestMemoryAccess operator|(GuestMemoryAccess left, GuestMemoryAccess right) {
    return static_cast<GuestMemoryAccess>(static_cast<uint8_t>(left) |
                                          static_cast<uint8_t>(right));
}
constexpr bool hasAccess(GuestMemoryAccess value, GuestMemoryAccess required) {
    return (static_cast<uint8_t>(value) & static_cast<uint8_t>(required)) != 0;
}

using AArch64GuestVector = std::array<uint64_t, 2>;

struct AArch64GuestMemoryRegion {
    uint64_t guestBase = 0;
    uint8_t* hostBase = nullptr;
    size_t size = 0;
    GuestMemoryAccess access = GuestMemoryAccess::Read;
};

class AArch64GuestMemoryMapper {
public:
    virtual ~AArch64GuestMemoryMapper() = default;
    virtual core::Status mapRegions(std::span<const AArch64GuestMemoryRegion> regions) = 0;
    virtual core::Status ensureRegions(std::span<const AArch64GuestMemoryRegion> regions) = 0;

    core::Status mapRegion(AArch64GuestMemoryRegion region) {
        return mapRegions(std::span<const AArch64GuestMemoryRegion>(&region, 1));
    }
};

struct AArch64GuestServiceCallFrame {
    std::array<uint64_t, 8> generalPurpose{};
    std::array<AArch64GuestVector, 8> vectors{};
    // AAPCS64 x8 carries the indirect result location for large aggregate returns.
    uint64_t indirectResult = 0;
    // AAPCS64 x9-x15 scratch registers. Ordinary C calls only marshal x0-x7,
    // but a few arm64 runtime entry points name the register carrying their
    // first argument (for example objc_retain_x10 / objc_release_x8).
    std::array<uint64_t, 7> scratchGeneralPurpose{}; // x9-x15
    // AAPCS64 callee-saved state. Provider transitions such as setjmp/longjmp
    // need these even though ordinary C calls only marshal x0-x7/v0-v7.
    std::array<uint64_t, 11> calleeSavedGeneralPurpose{}; // x19-x29
    std::array<AArch64GuestVector, 8> calleeSavedVectors{}; // v8-v15
    uint64_t scratch16 = 0;
    uint64_t linkRegister = 0;
    uint64_t invocationReturnAddress = 0;
    uint64_t stackPointer = 0;
    std::span<const AArch64GuestMemoryRegion> memory{};
    AArch64GuestMemoryMapper* memoryMapper = nullptr;
    // True when `memory` is sorted by guestBase and regions do not overlap.
    // Providers use this to binary-search the region list instead of scanning
    // hundreds of image segments on every guest pointer access.
    bool memorySortedDisjoint = false;
};

class AArch64GuestServiceDispatcher {
public:
    virtual ~AArch64GuestServiceDispatcher() = default;
    virtual core::Status dispatch(
        uint32_t service,
        AArch64GuestServiceCallFrame& frame) = 0;
};

struct AArch64GuestCall {
    uint64_t entryPoint = 0;
    uint64_t stackPointer = 0;
    std::array<uint64_t, 8> arguments{};
    size_t argumentCount = 0;
    uint64_t indirectResultAddress = 0;
    std::array<AArch64GuestVector, 8> vectorArguments{};
    size_t vectorArgumentCount = 0;
    AArch64GuestServiceDispatcher* serviceDispatcher = nullptr;
};

struct AArch64GuestCallResult {
    uint64_t x0 = 0;
    AArch64GuestVector v0{};
};

class AArch64GuestExecutor {
public:
    virtual ~AArch64GuestExecutor() = default;
    virtual core::Status invoke(
        const AArch64GuestCall& call,
        const std::vector<AArch64GuestMemoryRegion>& memory,
        AArch64GuestCallResult& out) = 0;
};

std::unique_ptr<AArch64GuestExecutor> makeDynarmicAArch64GuestExecutor();
bool dynarmicAArch64GuestExecutorAvailable() noexcept;

// Allows translated guest loads to read a host-owned address range directly
// (read-only) without adding it to the guest memory map. The Objective-C
// bridge uses this for host libobjc2 class objects, whose headers Swift's
// runtime inspects directly when canonicalizing Objective-C class metadata.
// Writes and instruction fetches from these ranges remain rejected.
void registerHostReadableRange(uint64_t address, size_t size);
// Allows translated guest loads and stores to access a bounded host-owned
// object allocation directly (for example libobjc2-allocated instances of
// guest shadow classes whose ivars are accessed by translated code).
void registerHostWritableRange(uint64_t address, size_t size);
bool isHostReadableRange(uint64_t address, size_t size);
bool isHostWritableRange(uint64_t address, size_t size);

}  // namespace mosaic::exec
