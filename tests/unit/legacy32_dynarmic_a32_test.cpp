/*
 * Mosaic — Dynarmic A32 Legacy32 smoke contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>
#include <DynarmicA32Backend.h>
#include <GuestAddressSpace.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>

using namespace mosaic::legacy32;

namespace {

bool require(bool condition, const char* message) {
    if (condition) return true;
    std::fprintf(stderr, "legacy32 dynarmic contract failed: %s\n", message);
    return false;
}

bool requireStatus(const mosaic::core::Status& status, const char* message) {
    if (status) return true;
    std::fprintf(stderr, "legacy32 dynarmic contract failed: %s: %s\n",
                 message, status.message.c_str());
    return false;
}

class ConsecutiveTokenRuntime final : public AOT32ExternalRuntime {
public:
    static constexpr uint32_t kFirst = 0xf1001000U;
    static constexpr uint32_t kSecond = kFirst + 4U;

    bool ownsTarget(uint32_t address) const override {
        return address == kFirst || address == kSecond;
    }

    mosaic::core::Status invoke(uint32_t address, Arm32State& state) override {
        invoked = address;
        state.r[0] = 7U;
        return mosaic::core::Status::ok();
    }

    uint32_t invoked = 0;
};

bool runExitSmoke() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x1000U, GuestAddressSpace::kPageSize, rwx), "map smoke code")) return false;
    constexpr std::array<uint32_t, 3> words = {0xE3A00007U, 0xE3A0C001U, 0xEF000080U};
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(sparse.write(0x1000U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())), "write smoke code")) return false;
    if (!requireStatus(sparse.protect(0x1000U, GuestAddressSpace::kPageSize, MemoryAccess::Read | MemoryAccess::Execute), "protect smoke code")) return false;
    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate smoke arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    Arm32State state; state.pc = 0x1000U;
    DynarmicA32RunConfig config; config.tickBudget = 1000;
    DynarmicA32RunResult result;
    if (!requireStatus(DynarmicA32Backend::run(state, arena, syscalls, config, result), "run smoke guest")) return false;
    return require(result.exited && result.exitCode == 7 && result.ticksExecuted > 0, "smoke guest exit contract");
}

bool runConsecutiveTokenBoundary() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x2000U, GuestAddressSpace::kPageSize, rwx), "map token code")) return false;
    // ldr r12,[pc,#8] ; blx r12 ; mov r12,#1 ; svc #0x80 ; .word firstToken
    constexpr std::array<uint32_t, 5> words = {
        0xE59FC008U, 0xE12FFF3CU, 0xE3A0C001U, 0xEF000080U,
        ConsecutiveTokenRuntime::kFirst,
    };
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(sparse.write(0x2000U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())), "write token code")) return false;
    if (!requireStatus(sparse.protect(0x2000U, GuestAddressSpace::kPageSize, MemoryAccess::Read | MemoryAccess::Execute), "protect token code")) return false;
    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate token arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    ConsecutiveTokenRuntime runtime;
    Arm32State state; state.pc = 0x2000U;
    DynarmicA32RunConfig config; config.tickBudget = 1000; config.externalRuntime = &runtime;
    DynarmicA32RunResult result;
    if (!requireStatus(DynarmicA32Backend::run(state, arena, syscalls, config, result), "run token guest")) return false;
    return require(runtime.invoked == ConsecutiveTokenRuntime::kFirst, "must dispatch fetched token, not adjacent token") &&
           require(result.exited && result.exitCode == 7, "token guest must resume at LR and exit");
}

}  // namespace

int main() {
    if (!require(DynarmicA32Backend::available(), "Dynarmic A32 backend unavailable")) return 1;
    if (!runExitSmoke()) return 1;
    if (!runConsecutiveTokenBoundary()) return 1;
    return 0;
}
