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
        ++invocationCount;
        state.r[0] = 7U;
        return mosaic::core::Status::ok();
    }

    uint32_t invoked = 0;
    uint32_t invocationCount = 0;
};

class TLSOverrideRuntime final : public AOT32ExternalRuntime {
public:
    static constexpr uint32_t kToken = 0xf1002000U;
    bool ownsTarget(uint32_t address) const override { return address == kToken; }
    mosaic::core::Status invoke(uint32_t, Arm32State& state) override {
        state.tpidrurw = 0x22U;
        return mosaic::core::Status::ok();
    }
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

bool runBoundaryWatchdogRefresh() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x3000U, GuestAddressSpace::kPageSize, rwx), "map watchdog code")) return false;
    // ldr r4,[pc,#24] ; mov r5,#0 ; loop: blx r4 ; add r5,#1 ; cmp r5,#50 ;
    // blt loop ; mov r12,#1 ; svc #0x80 ; .word firstToken
    constexpr std::array<uint32_t, 9> words = {
        0xE59F4018U, 0xE3A05000U, 0xE12FFF34U, 0xE2855001U, 0xE3550032U,
        0xBAFFFFFBU, 0xE3A0C001U, 0xEF000080U, ConsecutiveTokenRuntime::kFirst,
    };
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(sparse.write(0x3000U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())), "write watchdog code")) return false;
    if (!requireStatus(sparse.protect(0x3000U, GuestAddressSpace::kPageSize, MemoryAccess::Read | MemoryAccess::Execute), "protect watchdog code")) return false;
    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate watchdog arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    ConsecutiveTokenRuntime runtime;
    Arm32State state; state.pc = 0x3000U;
    DynarmicA32RunConfig config; config.tickBudget = 16U; config.externalRuntime = &runtime;
    DynarmicA32RunResult result;
    if (!requireStatus(DynarmicA32Backend::run(state, arena, syscalls, config, result), "run watchdog refresh guest")) return false;
    return require(runtime.invocationCount == 50U, "watchdog guest must cross all platform boundaries") &&
           require(result.exited && result.exitCode == 7, "watchdog guest must exit normally") &&
           require(result.ticksExecuted > config.tickBudget, "cumulative ticks must exceed one watchdog slice");
}

bool runTLSBoundaryRestore() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x5000U, GuestAddressSpace::kPageSize, rwx), "map TLS code")) return false;
    // mov r0,#0x11 ; mcr TPIDRURW,r0 ; ldr r4,token ; blx r4 ;
    // mrc r0,TPIDRURW ; mov r12,#1 ; svc #0x80 ; .word token
    constexpr std::array<uint32_t, 8> words = {
        0xE3A00011U, 0xEE0D0F50U, 0xE59F400CU, 0xE12FFF34U,
        0xEE1D0F50U, 0xE3A0C001U, 0xEF000080U, TLSOverrideRuntime::kToken,
    };
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(sparse.write(0x5000U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())), "write TLS code")) return false;
    if (!requireStatus(sparse.protect(0x5000U, GuestAddressSpace::kPageSize, MemoryAccess::Read | MemoryAccess::Execute), "protect TLS code")) return false;
    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate TLS arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    TLSOverrideRuntime runtime;
    Arm32State state; state.pc = 0x5000U;
    DynarmicA32RunConfig config; config.tickBudget = 1000U; config.externalRuntime = &runtime;
    DynarmicA32RunResult result;
    if (!requireStatus(DynarmicA32Backend::run(state, arena, syscalls, config, result), "run TLS guest")) return false;
    return require(result.exited && result.exitCode == 0x22, "TPIDRURW must follow restored guest thread state") &&
           require(state.tpidrurw == 0x22U, "saved ARM32 state must preserve TPIDRURW");
}

bool runExclusiveAccess() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x6000U, GuestAddressSpace::kPageSize, rwx),
                       "map exclusive code")) return false;
    if (!requireStatus(sparse.map(0x7000U, GuestAddressSpace::kPageSize,
                                  MemoryAccess::Read | MemoryAccess::Write),
                       "map exclusive data")) return false;

    // ldrex r2,[r0] ; add r2,#1 ; strex r3,r2,[r0] ; cmp r3,#0 ;
    // bne retry ; ldr r0,[r0] ; mov r12,#1 ; svc #0x80
    constexpr std::array<uint32_t, 8> words = {
        0xE1902F9FU, 0xE2822001U, 0xE1803F92U, 0xE3530000U,
        0x1AFFFFFAU, 0xE5900000U, 0xE3A0C001U, 0xEF000080U,
    };
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(
            sparse.write(0x6000U, std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())),
            "write exclusive code")) return false;
    constexpr uint32_t initial = 41U;
    if (!requireStatus(
            sparse.write(0x7000U, std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(&initial), sizeof(initial))),
            "write exclusive data")) return false;
    if (!requireStatus(sparse.protect(0x6000U, GuestAddressSpace::kPageSize,
                                      MemoryAccess::Read | MemoryAccess::Execute),
                       "protect exclusive code")) return false;

    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate exclusive arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    Arm32State state;
    state.pc = 0x6000U;
    state.r[0] = 0x7000U;
    DynarmicA32RunConfig config;
    config.tickBudget = 1000U;
    DynarmicA32RunResult result;
    if (!requireStatus(DynarmicA32Backend::run(state, arena, syscalls, config, result),
                       "run exclusive guest")) return false;

    uint32_t stored = 0U;
    if (!requireStatus(
            arena.read(0x7000U, std::span<uint8_t>(
                reinterpret_cast<uint8_t*>(&stored), sizeof(stored))),
            "read exclusive result")) return false;
    return require(result.exited && result.exitCode == 42,
                   "exclusive guest must exit with incremented value") &&
           require(stored == 42U,
                   "LDREX/STREX must update guest memory through the exclusive monitor");
}

bool runNoBoundaryWatchdog() {
    GuestAddressSpace sparse;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    if (!requireStatus(sparse.map(0x4000U, GuestAddressSpace::kPageSize, rwx), "map spin code")) return false;
    constexpr std::array<uint32_t, 1> words = {0xEAFFFFFEU}; // b .
    const auto bytes = std::as_bytes(std::span(words));
    if (!requireStatus(sparse.write(0x4000U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())), "write spin code")) return false;
    if (!requireStatus(sparse.protect(0x4000U, GuestAddressSpace::kPageSize, MemoryAccess::Read | MemoryAccess::Execute), "protect spin code")) return false;
    AOT32MemoryArena arena;
    if (!requireStatus(arena.populate(sparse), "populate spin arena")) return false;
    mosaic::vfs::VirtualFileSystem vfs;
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    Arm32State state; state.pc = 0x4000U;
    DynarmicA32RunConfig config; config.tickBudget = 32U;
    DynarmicA32RunResult result;
    const auto status = DynarmicA32Backend::run(state, arena, syscalls, config, result);
    return require(!status && status.code == mosaic::core::StatusCode::ResourceExhausted,
                   "boundary-free loop must trip watchdog");
}

}  // namespace

int main() {
    if (!require(DynarmicA32Backend::available(), "Dynarmic A32 backend unavailable")) return 1;
    if (!runExitSmoke()) return 1;
    if (!runConsecutiveTokenBoundary()) return 1;
    if (!runBoundaryWatchdogRefresh()) return 1;
    if (!runTLSBoundaryRestore()) return 1;
    if (!runExclusiveAccess()) return 1;
    if (!runNoBoundaryWatchdog()) return 1;
    return 0;
}
